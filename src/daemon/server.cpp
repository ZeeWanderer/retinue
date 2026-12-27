#include <array>
#include <args.hxx>
#include <cerrno>
#include <charconv>
#include <span>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <fcntl.h>
#include <uv.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

import retinue.arguments;
import retinue.daemon.admission;
import retinue.daemon.generation;
import retinue.daemon.storage.store;
import retinue.daemon.runtime;
import retinue.loop;
import retinue.paths;

namespace
{
	using namespace retinue::service;
	struct Broker;
	struct Peer
	{
		uv_pipe_t stream{};
		uv_write_t write{};
		uv_poll_t game{};
		retinue::session::Fd lifetime;
		unsigned closing{};
		int caller{};
		std::optional<Game> producer;
		bool uploading{};
		bool desktop{};
		bool demand{};
		Broker& owner;
		std::uint64_t token, deadline{}, request_id{};
		std::array<char, 4> header{};
		std::size_t filled{};
		std::string payload, output;
		Payload tail;

		Peer(Broker& broker, std::uint64_t id) : owner(broker), token(id) {}
		void close();
		Answer attach(AttachGame const&);
		void listen();
		void send(Response);
		void send_page(Delivery);
		void transmit();
		void read(ssize_t);
	};

	Demand background_demand(Notifications const& policy)
	{
		return policy.mode == Mode::persistent ? Demand::serve : Demand::idle;
	}

	// The unit default is fixed for the run. Overrides travel with the writer grant.
	std::optional<unsigned> idle_timeout_seconds()
	{
		auto* raw = std::getenv("RETINUE_IDLE_SECONDS");
		if (!raw) return 30;
		std::string_view text(raw);
		unsigned seconds{};
		auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seconds);
		if (error != std::errc{} || end != text.data() + text.size()) return {};
		return seconds;
	}

	struct Broker
	{
		uv_loop_t loop{};
		uv_pipe_t listener{};
		uv_timer_t timer{};
		uv_poll_t command{};
		bool pause{}, configurable{};
		std::optional<WorkerLifetime> lifetime;
		std::uint64_t idle_since{};
		std::map<std::uint64_t, std::unique_ptr<Peer>> peers;
		std::uint64_t next{};
		Runtime runtime;
		bool draining{};

		Broker(Store& db, Notifications initial) : runtime(db, std::move(initial)) {}

		void dispatch(Peer& peer, Request query)
		{
			peer.request_id = query.id;
			if (!admits(query.operation, peer.producer, peer.desktop))
				return peer.send({query.id, std::unexpected(Fault::conflict)});
			if (std::holds_alternative<ReadService>(query.operation) ||
				std::holds_alternative<SetLifetime>(query.operation))
			{
				if (auto* change = std::get_if<SetLifetime>(&query.operation))
				{
					if (!lifetime) return peer.send({query.id, std::unexpected(Fault::invalid)});
					if (!configurable) return peer.send({query.id, std::unexpected(Fault::incompatible)});
					lifetime->override_seconds = change->idle_seconds;
					idle_since = 0;
				}
				auto status = runtime.status();
				status.lifetime = lifetime;
				return peer.send({query.id, std::move(status)});
			}
			peer.demand = true;
			if (auto* attach = std::get_if<AttachGame>(&query.operation))
				return peer.send({query.id, peer.attach(*attach)});
			if (std::holds_alternative<AttachDesktop>(query.operation))
			{
				peer.desktop = true;
				runtime.desktop(true);
				return peer.send({query.id, DesktopLease{runtime.cursor().epoch}});
			}
			peer.deadline = UINT64_MAX;
			runtime.submit(peer.token, peer.caller, std::move(query.operation), peer.producer);
		}

		void accept()
		{
			auto handle = std::make_unique<Peer>(*this, ++next);
			auto& peer = *handle;
			if (uv_pipe_init(&loop, &peer.stream, 0)) return;
			peers.emplace(peer.token, std::move(handle));
			peer.stream.data = &peer;
			if (uv_accept(reinterpret_cast<uv_stream_t*>(&listener), reinterpret_cast<uv_stream_t*>(&peer.stream)) ||
				draining || peers.size() > 64)
				return peer.close();
			uv_os_fd_t fd;
			ucred credentials{};
			socklen_t length = sizeof(credentials);
			if (uv_fileno(reinterpret_cast<uv_handle_t*>(&peer.stream), &fd) ||
				getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) || length != sizeof(credentials) ||
				credentials.uid != geteuid())
				return peer.close();
			peer.caller = credentials.pid;
			peer.listen();
		}

		void stop()
		{
			if (draining) return;
			draining = true;
			runtime.stop();
			for (auto& [_, peer] : peers) peer->close();
			for (auto* handle : {reinterpret_cast<uv_handle_t*>(&listener), reinterpret_cast<uv_handle_t*>(&timer),
					 reinterpret_cast<uv_handle_t*>(&command)})
			{
				if (handle->loop) uv_close(handle, nullptr);
			}
		}

		void check_idle()
		{
			if (!lifetime || !lifetime->seconds() || draining) return;
			if (!runtime.idle())
			{
				idle_since = 0;
				return;
			}
			auto now = uv_now(&loop);
			if (!idle_since) idle_since = now;
			// Even a probe or a partial frame must finish before we give up the listener.
			if (!peers.empty() || now - idle_since < std::uint64_t(lifetime->seconds()) * 1000) return;
			pause = true;
			stop();
		}

		bool run(std::string const& directory)
		{
			if (uv_loop_init(&loop)) return false;
			loop.data = this;
			auto signal = [](uv_poll_t* handle, int status, int)
			{
				auto& broker = *static_cast<Broker*>(handle->loop->data);
				auto command = supervisor.receive(0);
				broker.pause = !status && command && command->phase == Phase::pause;
				broker.stop();
			};
			auto incoming = [](uv_stream_t* stream, int status)
			{
				if (!status) static_cast<Broker*>(stream->loop->data)->accept();
			};
			auto expire = [](uv_timer_t* timer)
			{
				auto& b = *static_cast<Broker*>(timer->loop->data);
				auto now = uv_now(timer->loop);
				b.runtime.tick();
				for (auto& [_, peer] : b.peers)
					if (now >= peer->deadline) peer->close();
				b.check_idle();
			};
			auto deliver = [this](std::uint64_t token, Answer result)
			{
				auto it = peers.find(token);
				if (it == peers.end()) return;
				auto& peer = *it->second;
				if (result)
				{
					if (auto* ack = std::get_if<StockReceipt>(&*result)) peer.uploading = !ack->published;
				}
				peer.send({peer.request_id, std::move(result)});
			};
			auto publish = [this](std::uint64_t token, Delivery payload)
			{
				auto it = peers.find(token);
				if (it != peers.end()) it->second->send_page(std::move(payload));
			};
			auto listen_copy = ::fcntl(inherited_listener, F_DUPFD_CLOEXEC, 6);
			bool attached =
				listen_copy >= 0 && !uv_pipe_init(&loop, &listener, 0) && !uv_pipe_open(&listener, listen_copy);
			if (!attached && listen_copy >= 0) ::close(listen_copy);
			bool started = runtime.start(loop, directory, lifetime.has_value(), deliver, publish) && attached &&
			               !uv_listen(reinterpret_cast<uv_stream_t*>(&listener), 64, incoming) &&
			               !uv_timer_init(&loop, &timer) && !uv_timer_start(&timer, expire, 1000, 1000) &&
			               !uv_poll_init(&loop, &command, supervisor.fd) &&
			               !uv_poll_start(&command, UV_READABLE, signal);
			if (started && supervisor.send(Phase::prepared, runtime.cursor().revision))
			{
				auto grant = supervisor.receive(-1);
				started = grant && grant->phase == Phase::serve && grant->revision == runtime.cursor().revision;
			}
			else started = false;
			if (started) runtime.serve();
			else stop();
			uv_run(&loop, UV_RUN_DEFAULT);
			return !uv_loop_close(&loop) && started;
		}
	};

	Answer Peer::attach(AttachGame const& requested)
	{
		for (auto const& [_, peer] : owner.peers)
			if (peer->producer == requested.game) return std::unexpected(Fault::busy);
		auto pin = retinue::session::pin_process(requested.process);
		if (!pin) return std::unexpected(Fault::expired);
		if (uv_poll_init(stream.loop, &game, pin->get())) return std::unexpected(Fault::storage);
		lifetime = std::move(*pin);
		game.data = this;
		if (uv_poll_start(
				&game, UV_READABLE, [](uv_poll_t* handle, int, int) { static_cast<Peer*>(handle->data)->close(); }))
		{
			close();
			return std::unexpected(Fault::storage);
		}
		producer = requested.game;
		GameLease lease{requested.game, owner.runtime.cursor().epoch, token};
		owner.runtime.attach(lease, caller, requested.process);
		return lease;
	}

	void Peer::close()
	{
		if (closing) return;
		auto lease = std::exchange(producer, {});
		if (!owner.draining) owner.runtime.disconnect(token, lease, desktop);
		// Both libuv handles borrow this peer until their close callbacks run.
		auto release = [](uv_handle_t* handle)
		{
			auto& p = *static_cast<Peer*>(handle->data);
			if (--p.closing) return;
			auto& broker = p.owner;
			// Only ordinary requests and leases earn a fresh idle window on disconnect.
			if (p.demand) broker.idle_since = 0;
			broker.peers.erase(p.token);
			if (broker.peers.empty()) broker.check_idle();
		};
		closing = 1;
		if (lifetime.get() >= 0)
		{
			++closing;
			uv_close(reinterpret_cast<uv_handle_t*>(&game), release);
		}
		uv_close(reinterpret_cast<uv_handle_t*>(&stream), release);
	}

	void Peer::listen()
	{
		filled = 0;
		payload.clear();
		request_id = 0;
		deadline = (producer && !uploading) || desktop ? UINT64_MAX : uv_now(stream.loop) + 10000;
		int rc = uv_read_start(
			reinterpret_cast<uv_stream_t*>(&stream),
			[](uv_handle_t* handle, size_t, uv_buf_t* buf)
			{
				auto& p = *static_cast<Peer*>(handle->data);
				auto part = p.payload.empty() ? std::span<char>(p.header) : std::span<char>(p.payload);
				*buf = uv_buf_init(part.data() + p.filled, unsigned(part.size() - p.filled));
			},
			[](uv_stream_t* stream, ssize_t n, uv_buf_t const*) { static_cast<Peer*>(stream->data)->read(n); });
		if (rc) close();
	}

	void Peer::read(ssize_t count)
	{
		if (!count) return;
		if (count < 0 || request_id) return close();
		if (deadline == UINT64_MAX) deadline = uv_now(stream.loop) + 10000;
		filled += count;
		if (payload.empty())
		{
			if (filled < header.size()) return;
			auto length = payload_size(header.data());
			if (!length || length > max_request) return close();
			payload.resize(length);
			filled = 0;
		}
		else if (filled == payload.size())
		{
			auto incoming = request(payload);
			if (desktop || !incoming || std::holds_alternative<MarketRequest>(incoming->operation))
				explicit_bzero(payload.data(), payload.size());
			payload.clear();
			filled = 0;
			if (!incoming) return send(incoming.error());
			owner.dispatch(*this, std::move(*incoming));
		}
	}

	void Peer::send(Response response)
	{
		if (uv_is_closing(reinterpret_cast<uv_handle_t*>(&stream))) return;
		output = frame(response);
		transmit();
	}

	void Peer::send_page(Delivery result)
	{
		if (uv_is_closing(reinterpret_cast<uv_handle_t*>(&stream))) return;
		if (!result) return send({request_id, std::unexpected(result.error())});
		tail = std::move(*result);
		output = response_header(request_id, tail->size());
		transmit();
	}

	void Peer::transmit()
	{
		deadline = uv_now(stream.loop) + 10000;
		auto* target = reinterpret_cast<uv_stream_t*>(&stream);
		uv_read_stop(target);
		uv_buf_t buffers[2]{uv_buf_init(output.data(), unsigned(output.size())), {}};
		// libuv borrows these bytes read-only until its completion callback.
		if (tail) buffers[1] = uv_buf_init(const_cast<char*>(tail->data()), unsigned(tail->size()));
		write.data = this;
		if (output.empty() || uv_write(&write, target, buffers, tail ? 2 : 1,
								  [](uv_write_t* req, int status)
								  {
									  auto& peer = *static_cast<Peer*>(req->data);
									  peer.tail.reset();
									  if (status) return peer.close();
									  if (!uv_is_closing(reinterpret_cast<uv_handle_t*>(&peer.stream))) peer.listen();
								  }))
			close();
	}

	int generation(std::string const& directory)
	{
#if defined(__GLIBC__)
		// Large catalog inputs and parser buffers are transient. Otherwise a
		// single cold scan raises glibc's adaptive threshold for the whole session.
		auto* tunables = std::getenv("GLIBC_TUNABLES");
		if (!std::getenv("MALLOC_MMAP_THRESHOLD_") &&
			!(tunables && std::strstr(tunables, "glibc.malloc.mmap_threshold=")))
			mallopt(M_MMAP_THRESHOLD, 1 << 20);
#endif
		struct stat held{}, target{};
		ucred peer{};
		socklen_t size = sizeof(peer);
		if (getsockopt(supervisor.fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.pid != ::getppid() ||
			peer.uid != geteuid() || fstat(inherited_lease, &held) || lstat(directory.c_str(), &target) ||
			!S_ISDIR(target.st_mode) || held.st_dev != target.st_dev || held.st_ino != target.st_ino ||
			flock(inherited_lease, LOCK_EX | LOCK_NB))
			return 1;
		auto database = directory + "/state.db";
		{
			auto db = Store::open(database, Store::Access::probe);
			if (!db) return 1;
			auto state = (*db)->load(0);
			if (!state || !supervisor.send(Phase::probed, state->cursor.revision)) return 1;
		}
		bool paused = false;
		while (auto command = supervisor.receive(-1))
		{
			if (command->phase == Phase::stop) return 0;
			// A reload can cross an idle pause. Its existing watermark already
			// satisfies the barrier; do not send a second acknowledgement.
			if (paused && command->phase == Phase::pause) continue;
			// A supervisor started before live policy support sends only the
			// prepare record. Never acknowledge an override it cannot transfer.
			bool configurable = command->phase == Phase::lifetime;
			std::optional<unsigned> override_seconds;
			if (configurable)
			{
				if (command->revision != unit_lifetime)
				{
					if (command->revision > UINT32_MAX) return 1;
					override_seconds = unsigned(command->revision);
				}
				command = supervisor.receive(-1);
				if (!command || command->phase != Phase::prepare_on_demand) return 1;
			}
			bool managed = command->phase == Phase::prepare_on_demand;
			if (!managed && command->phase != Phase::prepare) return 1;
			std::uint64_t final_revision{};
			{
				auto db = Store::open(database, Store::Access::existing);
				if (!db) return 1;
				std::uint64_t epoch{};
				if (getrandom(&epoch, sizeof(epoch), 0) != sizeof(epoch) || !epoch) return 1;
				auto initial = (*db)->load(epoch);
				if (!initial || initial->cursor.revision != command->revision) return 1;
				Broker broker(**db, *initial);
				if (managed)
				{
					auto timeout = idle_timeout_seconds();
					if (!timeout) return 1;
					broker.configurable = configurable;
					broker.lifetime = WorkerLifetime{*timeout, override_seconds};
				}
				if (!broker.run(directory)) return 1;
				if (!broker.pause) return 0;
				final_revision = broker.runtime.cursor().revision;
				if (broker.lifetime) override_seconds = broker.lifetime->override_seconds;
			}
			if (override_seconds && !supervisor.send(Phase::lifetime, *override_seconds)) return 1;
			if (!supervisor.send(Phase::paused, final_revision)) return 1;
			paused = true;
		}
		return 1;
	}

	bool claim_directory(int fd, bool managed)
	{
		// Managed startup is bounded by TimeoutStartSec. A direct launch can
		// race a dying worker's last close, but must not wait for a live daemon.
		if (managed) return !flock(fd, LOCK_EX);
		if (!flock(fd, LOCK_EX | LOCK_NB)) return true;
		if (errno != EWOULDBLOCK) return false;

		// Only during single-threaded startup. Interrupt the blocking kernel
		// wait, including if the process was descheduled just before flock.
		struct sigaction interrupt{}, previous{};
		interrupt.sa_handler=[](int) {};
		sigemptyset(&interrupt.sa_mask);
		if (sigaction(SIGALRM, &interrupt, &previous)) return false;
		sigset_t alarm, mask;
		sigemptyset(&alarm);
		sigaddset(&alarm, SIGALRM);
		auto unblocked = sigprocmask(SIG_UNBLOCK, &alarm, &mask) == 0;
		itimerval timer{{1, 0}, {1, 0}}, off{};
		bool acquired = unblocked && !setitimer(ITIMER_REAL, &timer, nullptr) && !flock(fd, LOCK_EX);
		setitimer(ITIMER_REAL, &off, nullptr);
		if (unblocked) sigprocmask(SIG_SETMASK, &mask, nullptr);
		sigaction(SIGALRM, &previous, nullptr);
		return acquired;
	}

	enum class Startup
	{
		direct,
		activated,
		probe,
		import_state
	};

	int serve(std::string const& directory, Startup mode, std::optional<Import> const& source = {})
	{
		bool probe = mode == Startup::probe;
		bool managed = mode == Startup::activated;
		auto timeout = managed ? idle_timeout_seconds() : std::optional<unsigned>{0};
		if (!timeout)
		{
			std::fputs("RETINUE_IDLE_SECONDS must be a nonnegative integer\n", stderr);
			return 2;
		}
		Activation manager;
		if (managed && !manager.inherit())
		{
			std::fputs("Expected one systemd Unix stream listener and notification channel\n", stderr);
			return 1;
		}
		auto socket = directory + "/service-v1.sock";
		if (!directory.starts_with('/') || (mode == Startup::direct && socket.size() >= sizeof(sockaddr_un::sun_path)))
		{
			std::fputs("Expected a short absolute service directory path\n", stderr);
			return 2;
		}
		umask(0077);
		if (!probe && mkdir(directory.c_str(), 0700) && errno != EEXIST) return 1;
		retinue::session::Fd root(open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
		struct stat st{};
		if (root.get() < 0 || fstat(root.get(), &st) || st.st_uid != geteuid() || (st.st_mode & 0077))
		{
			std::fputs("Service directory must be private and owned by this user\n", stderr);
			return 1;
		}
		if (!probe && !claim_directory(root.get(), managed))
		{
			std::fputs("Service directory in use\n", stderr);
			return 1;
		}
		// Login and crash recovery can start the unit with no client waiting.
		// Start a generation only for a pinned unit or persisted background work.
		auto activate = [&](Demand demand)
		{
			return supervise(directory, Activation::listener, root.get(), manager, demand);
		};
		bool resume = *timeout && manager.quiet_start();
		bool fresh = faccessat(root.get(), "state.db", F_OK, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
		if (!probe && (!resume || fresh))
		{
			auto input = source;
			if ((managed && fresh) || (input && !input->notifications && !input->builds))
			{
				auto existing = Import::discover();
				if (!existing)
				{
					std::fprintf(stderr, "%s\n", existing.error().operation.data());
					return 1;
				}
				if (resume && !existing->notifications && !existing->builds) return activate(Demand::idle);
				input = std::move(*existing);
			}
			auto result = Store::initialize(directory, root.get(), input);
			if (!result)
			{
				std::fprintf(stderr, "%s\n", result.error().operation.data());
				return 1;
			}
			if (mode == Startup::import_state)
			{
				std::puts("Imported and verified Retinue data");
				return 0;
			}
		}
		auto db = Store::open(directory + "/state.db", probe ? Store::Access::probe : Store::Access::existing);
		if (!db)
		{
			std::fprintf(stderr, "%s\n", db.error().operation.data());
			return 1;
		}
		auto initial = (*db)->load(0);
		if (!initial) return 1;
		if (probe)
		{
			std::printf("revision %llu\n", static_cast<unsigned long long>(initial->cursor.revision));
			return 0;
		}
		db->reset();
		if (managed) return activate(resume ? background_demand(*initial) : Demand::serve);

		if (!lstat(socket.c_str(), &st))
		{
			if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid() || unlink(socket.c_str())) return 1;
		}
		else if (errno != ENOENT) return 1;
		retinue::session::Fd listener(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
		sockaddr_un name{};
		name.sun_family = AF_UNIX;
		std::memcpy(name.sun_path, socket.c_str(), socket.size() + 1);
		if (listener.get() < 0 || bind(listener.get(), reinterpret_cast<sockaddr*>(&name), sizeof(name))) return 1;
		struct stat bound{};
		if (lstat(socket.c_str(), &bound)) return 1;
		int result =
			listen(listener.get(), 64) ? 1 : supervise(directory, listener.get(), root.get(), manager, Demand::serve);
		if (!lstat(socket.c_str(), &st) && st.st_dev == bound.st_dev && st.st_ino == bound.st_ino)
			unlink(socket.c_str());
		return result;
	}
} // namespace

int main(int argc, char** argv)
{
	std::signal(SIGPIPE, SIG_IGN);
	if (argc == 3 && std::string_view(argv[1]) == "--generation") return generation(argv[2]);
	using namespace retinue::arguments;
	Parser cli("retinue-daemon", "Run or inspect the local Retinue service.");
	args::Group modes(cli, "Choose one mode:", args::Group::Validators::Xor);
	Option directory(modes, "path", "Run in a private directory", {"directory"}, Options::Single);
	Option activated(modes, "path", "Serve an inherited socket", {"activated"}, Options::Single);
	Option check(modes, "path", "Check a stored generation", {"check"}, Options::Single);
	Option migrate(modes, "directory", "Import data into a new store", {"import"}, Options::Single);
	Option settings(cli, "file", "Import notification settings", {"notifications"}, Options::Single);
	Option builds(cli, "file", "Import saved build groups", {"builds"}, Options::Single);
	if (auto code = cli.parse(argc, argv)) return *code;
	if (!migrate && (settings || builds))
	{
		std::fputs("retinue-daemon: --notifications and --builds require --import DIRECTORY\n", stderr);
		return 2;
	}
	if (migrate)
	{
		Import input;
		if (settings) input.notifications = args::get(settings);
		if (builds) input.builds = args::get(builds);
		return serve(args::get(migrate), Startup::import_state, input);
	}
	if (activated) return serve(args::get(activated), Startup::activated);
	if (check) return serve(args::get(check), Startup::probe);
	return serve(args::get(directory), Startup::direct);
}
