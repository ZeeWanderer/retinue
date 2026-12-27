module;
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <string>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

module retinue.daemon.generation;
import retinue.loop;
import retinue.executable;

namespace retinue::service
{
	static_assert(sizeof(Message) == 16);

	bool Gate::send(Phase phase, std::uint64_t revision) const
	{
		Message packet{1, phase, revision};
		ssize_t sent;
		do sent = ::send(fd, &packet, sizeof(packet), MSG_NOSIGNAL);
		while (sent < 0 && errno == EINTR);
		return sent == sizeof(packet);
	}

	std::optional<Message> Gate::receive(int timeout_ms) const
	{
		pollfd wait{fd, POLLIN, 0};
		int count;
		do count = ::poll(&wait, 1, timeout_ms);
		while (count < 0 && errno == EINTR);
		Message packet{};
		if (count != 1 || ::recv(fd, &packet, sizeof(packet), MSG_TRUNC | MSG_DONTWAIT) != sizeof(packet) ||
			packet.version != 1)
			return {};
		return packet;
	}

	namespace
	{
		using session::Fd;
		constexpr int timeout = 5000;

		std::string replacement_path()
		{
			// Keep the installed alias (not the resolved Homebrew keg) across
			// updates, but never trust argv[0] alone as an executable.
			struct stat running{}, installed{};
			if (program_invocation_name && program_invocation_name[0] == '/' && !::stat("/proc/self/exe", &running) &&
				!::stat(program_invocation_name, &installed) && running.st_dev == installed.st_dev &&
				running.st_ino == installed.st_ino)
				return program_invocation_name;

			std::array<char, 4096> path{};
			auto n = ::readlink("/proc/self/exe", path.data(), path.size());
			if (n <= 0 || std::size_t(n) >= path.size()) return {};
			return {path.data(), std::size_t(n)};
		}

		using executable::Stamp;

		// Stage exchanges the entire prefix even for an unrelated client update.
		// Compare content only for a new file, against the *worker*, not this
		// long-lived supervisor. Pin the inspected image through exec.
		Fd updated_image(std::string const& path, pid_t worker, std::optional<Stamp>& observed)
		{
			auto candidate = Stamp::at(path.c_str());
			if (!candidate || candidate == observed) return Fd{};
			Fd image(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY));
			struct stat info{};
			if (::fstat(image.get(), &info) || Stamp::of(info) != candidate ||
				(info.st_uid != ::geteuid() && info.st_uid != 0) || (info.st_mode & S_IWOTH))
				return Fd{};

			auto running = "/proc/" + std::to_string(worker) + "/exe";
			auto active = Stamp::at(running.c_str());
			if (!active) return Fd{};
			bool unchanged = active == candidate;
			if (!unchanged && active->size == candidate->size)
			{
				Fd current(::open(running.c_str(), O_RDONLY | O_CLOEXEC));
				auto old = executable::digest(current.get(), *active);
				auto next = executable::digest(image.get(), *candidate);
				if (!old || !next) return Fd{};
				unchanged = *old == *next;
			}
			observed = candidate;
			if (unchanged) return Fd{};
			return image;
		}

		struct Worker
		{
			pid_t pid = -1;
			Fd channel;
			Worker() = default;
			Worker(Worker const&) = delete;
			~Worker()
			{
				retire();
			}
			Gate gate() const
			{
				return {channel.get()};
			}

			void retire()
			{
				if (pid < 0) return;
				if (gate().send(Phase::stop))
				{
					pollfd wait{channel.get(), POLLIN, 0};
					::poll(&wait, 1, timeout);
				}
				// The worker closes the channel on exit. Never keep a failed candidate
				// alive while resuming a writer, including a wedged startup.
				if (::waitpid(pid, nullptr, WNOHANG) != pid)
				{
					::kill(pid, SIGKILL);
					while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
					{
					}
				}
				pid = -1;
				channel = Fd{};
			}

			bool spawn(
				std::string const& executable, std::string const& directory, int listener, int lease, int image = -1)
			{
				int sockets[2];
				if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)) return false;
				channel = Fd(sockets[0]);
				Fd child(sockets[1]);
				auto parent = ::getpid();
				// This owner stays single-threaded. Only workers start libuv and the CPU pool.
				pid = ::fork();
				if (pid < 0) return false;
				if (!pid)
				{
					if (::prctl(PR_SET_PDEATHSIG, SIGKILL) || ::getppid() != parent) _exit(126);
					int a = ::fcntl(child.get(), F_DUPFD_CLOEXEC, 6);
					int b = ::fcntl(listener, F_DUPFD_CLOEXEC, 6);
					int c = ::fcntl(lease, F_DUPFD_CLOEXEC, 6);
					int binary = image < 0 ? -1 : ::fcntl(image, F_DUPFD_CLOEXEC, 6);
					if (::dup2(a, supervisor.fd) < 0 || ::dup2(b, inherited_listener) < 0 ||
						::dup2(c, inherited_lease) < 0)
						_exit(126);
					::unsetenv("NOTIFY_SOCKET");
					if (image < 0)
						::execl(executable.c_str(), executable.c_str(), "--generation", directory.c_str(), nullptr);
					else if (binary >= 0)
					{
						char* const args[]{const_cast<char*>(executable.c_str()), const_cast<char*>("--generation"),
							const_cast<char*>(directory.c_str()), nullptr};
						::fexecve(binary, args, environ);
					}
					_exit(127);
				}
				child = Fd{};
				return true;
			}

			std::optional<std::uint64_t> expect(Phase phase) const
			{
				auto answer = gate().receive(timeout);
				if (!answer || answer->phase != phase) return {};
				return answer->revision;
			}

			struct Handoff
			{
				std::uint64_t revision;
				std::uint64_t lifetime;
			};

			std::optional<Handoff> checkpoint() const
			{
				auto reply = gate().receive(timeout);
				auto lifetime = unit_lifetime;
				if (reply && reply->phase == Phase::lifetime)
				{
					lifetime = reply->revision;
					if (lifetime > UINT32_MAX) return {};
					reply = gate().receive(timeout);
				}
				if (!reply || reply->phase != Phase::paused) return {};
				return Handoff{reply->revision, lifetime};
			}

			bool activate(Handoff state, bool managed) const
			{
				if (managed && !gate().send(Phase::lifetime, state.lifetime)) return false;
				auto revision = state.revision;
				auto prepare = managed ? Phase::prepare_on_demand : Phase::prepare;
				if (!gate().send(prepare, revision) || expect(Phase::prepared) != revision) return false;
				// This is the authority transfer. Never roll back across a successful grant.
				return gate().send(Phase::serve, revision);
			}
		};

	} // namespace

	int supervise(std::string const& directory, int listener, int lease, Activation const& manager, Demand demand)
	{
		sigset_t mask;
		sigemptyset(&mask);
		for (int signal : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&mask, signal);
		if (::sigprocmask(SIG_BLOCK, &mask, nullptr)) return 1;
		if (demand == Demand::idle) return manager.retire_idle();
		Fd signals(::signalfd(-1, &mask, SFD_CLOEXEC));
		if (signals.get() < 0) return 1;

		auto executable = replacement_path();
		if (executable.empty()) return 1;
		Worker workers[2];
		unsigned live = 0;
		// A prefix switch during startup must not change the initial image.
		if (!workers[live].spawn("/proc/self/exe", directory, listener, lease)) return 1;
		auto initial = workers[live].expect(Phase::probed);
		if (!initial || !workers[live].activate({*initial, unit_lifetime}, manager.managed())) return 1;
		if (!manager.ready("ready")) return 1;
		auto observed = Stamp::at("/proc/self/exe");
		for (;;)
		{
			auto& active = workers[live];
			pollfd wait[]{{signals.get(), POLLIN, 0}, {active.channel.get(), POLLIN, 0}};
			// The installed alias may change above the executable directory (e.g. Homebrew opt).
			int events = ::poll(wait, 2, manager.managed() ? 5000 : -1);
			if (events < 0)
			{
				if (errno == EINTR) continue;
				return 1;
			}
			if (wait[1].revents)
			{
				// An exit or broken channel is still failure. A managed worker
				// may explicitly give up its grant after all demand expires.
				if (!manager.managed() || !active.checkpoint()) return 1;
				manager.stopping();
				return 0;
			}
			Fd image;
			if (!events)
			{
				image = updated_image(executable, active.pid, observed);
				if (image.get() < 0) continue;
			}
			else
			{
				signalfd_siginfo event{};
				if (::read(signals.get(), &event, sizeof(event)) != sizeof(event)) return 1;
				if (event.ssi_signo != SIGHUP)
				{
					manager.stopping();
					return 0;
				}
				observed = Stamp::at(executable.c_str());
			}
			if (!manager.reloading()) return 1;

			auto& candidate = workers[1 - live];
			if (!candidate.spawn(executable, directory, listener, lease, image.get()) ||
				!candidate.expect(Phase::probed) || (image.get() >= 0 && Stamp::at(executable.c_str()) != observed))
			{
				candidate.retire();
				if (!manager.ready("rejected")) return 1;
				continue;
			}
			if (!active.gate().send(Phase::pause)) return 1;
			auto state = active.checkpoint();
			if (!state) return 1;
			if (!candidate.activate(*state, manager.managed()))
			{
				candidate.retire();
				if (!active.activate(*state, manager.managed())) return 1;
				if (!manager.ready("resumed")) return 1;
				continue;
			}
			live = 1 - live;
			active.retire();
			if (!manager.ready("replaced")) return 1;
		}
	}
} // namespace retinue::service
