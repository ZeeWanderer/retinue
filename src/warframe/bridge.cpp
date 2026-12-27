module;

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <optional>
#include <picosha2.h>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/pidfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

module retinue.warframe.events;
import retinue.runtime;
import retinue.tool;

namespace retinue::warframe::detail
{
	namespace
	{
		namespace fs = std::filesystem;
		using session::Fd;
		using session::Poll;

		bool executable(fs::path const& path)
		{
			struct stat st{};
			return path.is_absolute() && !::stat(path.c_str(), &st) && S_ISREG(st.st_mode) &&
			       !::access(path.c_str(), X_OK);
		}

		Result<fs::path> loader(session::ProcessId process, session::Proton const& proton)
		{
			auto const& env = proton.runtime;
			if (auto it = env.find("WINELOADER"); it != env.end() && executable(it->second)) return it->second;
			if (auto it = env.find("STEAM_COMPAT_TOOL_PATHS"); it != env.end())
			{
				std::string_view paths(it->second);
				while (!paths.empty())
				{
					auto end = paths.find(':');
					auto tool = fs::path(paths.substr(0, end)) / "files/bin";
					for (auto const* name : {"wine64", "wine"})
						if (executable(tool / name)) return tool / name;
					if (end == paths.npos) break;
					paths.remove_prefix(end + 1);
				}
			}
			std::error_code ec;
			auto exe = fs::read_symlink("/proc/" + std::to_string(process.pid) + "/exe", ec);
			if (!ec)
			{
				for (auto const* name : {"wine64", "wine"})
				{
					auto base = exe.filename();
					if ((base == name || base == std::string(name) + "-preloader") &&
						executable(exe.parent_path() / name))
						return exe.parent_path() / name;
				}
			}
			return fail(Errc::io, "cannot locate the game's Wine loader");
		}

		Status await_listener(int output, int game, int stop)
		{
			Poll poll;
			auto cancelled = poll.add(stop);
			auto exited = poll.add(game);
			auto data = poll.add(output);
			auto deadline = Poll::Clock::now() + std::chrono::seconds(5);
			char marker[4];
			for (std::size_t i = 0; i < sizeof(marker);)
			{
				if (auto status = poll.wait(deadline); !status) return status;
				if (poll.readable(cancelled)) return fail(Errc::cancelled, "debug listener cancelled");
				if (poll.readable(exited)) return fail(Errc::io, "Warframe exited");
				if (!poll.readable(data)) return fail(Errc::io, "debug listener startup timed out");
				auto n = ::read(output, marker + i, sizeof(marker) - i);
				if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
				if (n <= 0) return fail(Errc::io, "debug helper stopped before listening");
				i += n;
			}
			if (std::memcmp(marker, "DBW1", 4)) return fail(Errc::decode, "invalid debug helper handshake");
			return {};
		}

		struct Producer
		{
			pid_t pid = -1;

			~Producer()
			{
				if (pid <= 0) return;
				::kill(pid, SIGKILL);
				while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
				{
				}
			}

			Result<Fd> start(session::ProcessId process, session::Proton const& proton, int game, int stop)
			{
				auto wine = loader(process, proton);
				if (!wine) return std::unexpected(wine.error());
				auto* path = std::getenv("WFCOMPANION_DEBUG_BRIDGE");
				bool bundled = !path || !*path;
				fs::path helper;
				if (bundled)
				{
					auto const& installed = session::installed_executable();
					if (!installed) return std::unexpected(installed.error());
					helper = fs::path(*installed).parent_path().parent_path() / "libexec/wfcompanion-debug-output.exe";
				}
				else helper = path;
				std::error_code ec;
				if (!fs::is_regular_file(helper, ec)) return fail(Errc::io, "Warframe debug helper not found");

				std::vector<std::string> additions;
				for (auto const& [name, value] : proton.runtime)
					if (name != "STEAM_COMPAT_TOOL_PATHS") additions.push_back(name + "=" + value);
				additions.push_back("WINEPREFIX=" + *proton.wine_prefix);
				additions.emplace_back("WINEDEBUG=-all");
				std::vector<char*> env;
				for (char** item = environ; *item; ++item)
				{
					std::string_view entry(*item);
					auto name = entry.substr(0, entry.find('='));
					if (name != "WINEDEBUG" && name != "WINEPREFIX" && !proton.runtime.contains(std::string(name)))
						env.push_back(*item);
				}
				for (auto& item : additions) env.push_back(item.data());
				env.push_back(nullptr);
				int pipe[2];
				if (::pipe2(pipe, O_CLOEXEC)) return fail(Errc::io, "create debug output pipe", errno);
				Fd reader(pipe[0]), writer(pipe[1]);
				if (::fcntl(reader.get(), F_SETFL, O_NONBLOCK))
					return fail(Errc::io, "configure debug output pipe", errno);
				auto cmd = wine->string(), program = helper.string();
				// Explicit external helpers retain the original record-only protocol.
				char announce[] = "--announce-ready";
				char* args[]{cmd.data(), program.data(), bundled ? announce : nullptr, nullptr};
				auto child = session::spawn_tool(args, {-1, writer.get(), -1}, {}, env.data());
				if (!child) return std::unexpected(child.error());
				pid = *child;
				if (bundled)
				{
					writer = Fd{};
					auto ready = await_listener(reader.get(), game, stop);
					if (!ready) return std::unexpected(ready.error());
				}
				return reader;
			}
		};

		struct Hub
		{
			Fd lock, listener;
			std::string bound;
			std::vector<Fd> subscribers;

			~Hub()
			{
				if (!bound.empty()) ::unlink(bound.c_str());
			}

			Result<Fd> acquire(std::string const& prefix, int stop)
			{
				auto root = session::game_runtime("warframe");
				if (!root) return std::unexpected(root.error());
				std::error_code ec;
				auto path = fs::canonical(prefix, ec);
				if (ec || !fs::is_directory(path, ec)) return fail(Errc::invalid, "invalid Proton prefix");
				auto key = "dbwin-" + picosha2::hash256_hex_string(path.native()).substr(0, 16);
				auto socket = (*root / (key + ".sock")).native();
				sockaddr_un address{};
				address.sun_family = AF_UNIX;
				if (socket.size() >= sizeof(address.sun_path)) return fail(Errc::invalid, "debug socket path too long");
				std::memcpy(address.sun_path, socket.c_str(), socket.size() + 1);
				auto* addr = reinterpret_cast<sockaddr*>(&address);
				lock = Fd(::open(
					(*root / (key + ".lock")).c_str(), O_CREAT | O_CLOEXEC | O_RDWR | O_NOFOLLOW | O_NONBLOCK, 0600));
				struct stat st{};
				if (lock.get() < 0 || ::fstat(lock.get(), &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid())
					return fail(Errc::io, "open debug ownership lock");
				Poll waiting;
				auto cancel = waiting.add(stop);
				auto deadline = Poll::Clock::now() + std::chrono::seconds(6);
				while (Poll::Clock::now() < deadline)
				{
					Fd fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
					if (fd.get() < 0) return fail(Errc::io, "open debug socket", errno);
					if (!::flock(lock.get(), LOCK_EX | LOCK_NB))
					{
						if (!::lstat(socket.c_str(), &st) && (!S_ISSOCK(st.st_mode) || ::unlink(socket.c_str())))
							return fail(Errc::io, "unexpected debug socket entry");
						if (::bind(fd.get(), addr, sizeof(address))) return fail(Errc::io, "bind debug socket", errno);
						bound = socket;
						if (::chmod(socket.c_str(), 0600)) return fail(Errc::io, "protect debug socket", errno);
						listener = std::move(fd);
						return Fd{};
					}
					if (errno != EWOULDBLOCK) return fail(Errc::io, "lock debug owner", errno);
					if (!::connect(fd.get(), addr, sizeof(address))) return fd;
					if (errno != ENOENT && errno != ECONNREFUSED && errno != EAGAIN)
						return fail(Errc::io, "connect to debug owner", errno);
					// The owner may have taken the lock but not bound the socket yet.
					auto status = waiting.wait(Poll::Clock::now() + std::chrono::milliseconds(25));
					if (!status) return std::unexpected(status.error());
					if (waiting.readable(cancel)) return fail(Errc::cancelled, "debug subscription cancelled");
				}
				return fail(Errc::io, "debug owner not accepting subscribers");
			}

			void accept_clients()
			{
				for (int i = 0; i < 16; ++i)
				{
					Fd client(::accept4(listener.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
					if (client.get() < 0) return;
					if (subscribers.size() < 16) subscribers.push_back(std::move(client));
				}
			}

			void broadcast(char const* data, std::size_t size)
			{
				// A partial write ends that subscription. Never block the game or
				// resume at the next header in a truncated stream.
				std::erase_if(subscribers,
					[&](Fd const& client) { return ::send(client.get(), data, size, MSG_NOSIGNAL) != ssize_t(size); });
			}
		};

		// The Win32 and local subscription wire formats are identical.
		struct Framer
		{
			static constexpr std::size_t header = 8, maximum = 4092;
			std::array<char, 16384> data;
			std::size_t pending{};

			Status read(int fd, Hub& hub, Receiver& receiver)
			{
				auto count = ::read(fd, data.data() + pending, data.size() - pending);
				if (count < 0 && (errno == EAGAIN || errno == EINTR)) return {};
				if (count < 0) return fail(Errc::io, "debug stream read failed", errno);
				if (count == 0)
				{
					if (pending) return fail(Errc::decode, "truncated debug record");
					return fail(Errc::io, "debug stream ended");
				}
				pending += count;
				std::size_t offset = 0;
				while (pending - offset >= header)
				{
					auto* record = data.data() + offset;
					std::uint32_t sender, size;
					static_assert(std::endian::native == std::endian::little);
					std::memcpy(&sender, record, 4);
					std::memcpy(&size, record + 4, 4);
					if (size > maximum) return fail(Errc::decode, "oversized debug record");
					if (pending - offset < header + size) break;
					DebugLine line{
						Poll::Clock::now(), std::chrono::system_clock::now(), sender, {record + header, size}};
					hub.broadcast(record, header + size);
					receiver.push(std::move(line));
					offset += header + size;
				}
				pending -= offset;
				if (offset && pending) std::memmove(data.data(), data.data() + offset, pending);
				return {};
			}
		};
	} // namespace

	Status stream(session::ProcessId process, session::Proton const& proton, int stop, Receiver& receiver)
	{
		Fd game(::pidfd_open(process.pid, 0));
		auto identity = session::identify(process.pid);
		if (game.get() < 0 || !identity || *identity != process) return fail(Errc::invalid, "Warframe process changed");
		Hub hub;
		Producer helper;
		auto source = hub.acquire(*proton.wine_prefix, stop);
		if (!source) return std::unexpected(source.error());
		if (hub.listener.get() >= 0)
		{
			source = helper.start(process, proton, game.get(), stop);
			if (!source) return std::unexpected(source.error());
			if (::listen(hub.listener.get(), 16)) return fail(Errc::io, "listen on debug socket", errno);
		}
		receiver.connected();
		Framer framer;
		Poll poll;
		auto cancelled = poll.add(stop);
		auto closed = poll.add(game.get());
		auto incoming = poll.add(hub.listener.get());
		auto input = poll.add(source->get());
		for (;;)
		{
			if (auto result = poll.wait(); !result) return result;
			if (poll.readable(cancelled)) return {};
			if (poll.readable(closed)) return fail(Errc::io, "Warframe exited");
			if (poll.readable(incoming)) hub.accept_clients();
			if (poll.readable(input))
			{
				auto status = framer.read(source->get(), hub, receiver);
				if (!status) return status;
			}
		}
	}
} // namespace retinue::warframe::detail
