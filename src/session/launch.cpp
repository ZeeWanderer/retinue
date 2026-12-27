module;

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <functional>
#include <limits.h>
#include <memory>
#include <optional>
#include <pthread.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

module retinue.launch;
import retinue.signals;
import retinue.executable;

namespace retinue::session
{
	namespace
	{
		using Clock = Poll::Clock;
		using namespace std::chrono_literals;

		using executable::Digest;
		using executable::digest;
		using executable::Stamp;

		Result<std::string> installation_path()
		{
			char buffer[PATH_MAX];
			auto n = ::readlink("/proc/self/exe", buffer, sizeof(buffer));
			if (n < 0 || n == sizeof(buffer)) return fail(Errc::io, "locate executable", errno);
			std::string path(buffer, n);
			if (path.ends_with(" (deleted)")) path.resize(path.size() - 10);
			// Homebrew updates opt atomically, not the executable in the old keg.
			auto cellar = path.rfind("/Cellar/");
			if (cellar != path.npos)
			{
				auto name = cellar + 8;
				auto version = path.find('/', name);
				if (version != path.npos)
				{
					auto file = path.find('/', version + 1);
					if (file != path.npos)
					{
						auto stable =
							path.substr(0, cellar) + "/opt/" + path.substr(name, version - name) + path.substr(file);
						if (Stamp::at(stable.c_str()) == Stamp::at("/proc/self/exe")) return stable;
					}
				}
			}
			return path;
		}

		Result<pid_t> spawn_game(char** command, sigset_t mask)
		{
			posix_spawnattr_t attr;
			int err = ::posix_spawnattr_init(&attr);
			if (err) return fail(Errc::io, "initialize game launch", err);
			pid_t pid{};
			err = ::posix_spawnattr_setsigmask(&attr, &mask);
			if (!err) err = ::posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
			if (!err) err = ::posix_spawnp(&pid, *command, nullptr, &attr, command, environ);
			::posix_spawnattr_destroy(&attr);
			if (err) return fail(Errc::io, "launch game", err);
			return pid;
		}

		Result<std::optional<int>> exit_status(pid_t pid)
		{
			int status{};
			pid_t rc;
			do rc = ::waitpid(pid, &status, WNOHANG);
			while (rc < 0 && errno == EINTR);
			if (rc < 0) return fail(Errc::io, "observe process", errno);
			if (!rc) return std::nullopt;
			if (WIFEXITED(status)) return WEXITSTATUS(status);
			if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
			return std::nullopt;
		}

		// Probes are owned, unlike launched games. Destruction always cancels a
		// pending validation, including on signal, child exit and timeout.
		struct Probe
		{
			Fd image, checkpoint, reply, process;
			pid_t pid{};
			Digest original{};
			Clock::time_point deadline{};

			~Probe()
			{
				if (pid <= 0) return;
				::kill(pid, SIGKILL);
				while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
				{
				}
			}

			Status begin(std::string const& installed, Stamp candidate, Fd state)
			{
				image = Fd(::open(installed.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
				if (image.get() < 0) return fail(Errc::io, "open candidate", errno);
				auto hash = digest(image.get(), candidate);
				if (!hash) return std::unexpected(hash.error());
				original = *hash;
				checkpoint = std::move(state);
				int outputs[2];
				if (::pipe2(outputs, O_CLOEXEC | O_NONBLOCK) < 0) return fail(Errc::io, "candidate pipe", errno);
				reply = Fd(outputs[0]);
				Fd writer(outputs[1]);
				auto path = "/proc/" + std::to_string(::getpid()) + "/fd/" + std::to_string(image.get());
				char flag[] = "--reload-check";
				char* argv[]{path.data(), flag, nullptr};
				posix_spawn_file_actions_t actions;
				int err = ::posix_spawn_file_actions_init(&actions);
				if (err) return fail(Errc::io, "prepare validation", err);
				err = ::posix_spawn_file_actions_adddup2(&actions, writer.get(), STDOUT_FILENO);
				if (!err) err = ::posix_spawn_file_actions_adddup2(&actions, checkpoint.get(), STDIN_FILENO);
				if (!err) err = ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
				pid_t launched{};
				if (!err) err = ::posix_spawn(&launched, path.c_str(), &actions, nullptr, argv, environ);
				::posix_spawn_file_actions_destroy(&actions);
				if (err) return fail(Errc::io, "launch validation", err);
				pid = launched;
				process = Fd(::pidfd_open(pid, 0));
				if (process.get() < 0) return fail(Errc::io, "observe validation", errno);
				deadline = Clock::now() + 5s;
				return {};
			}

			Status advance(Replacement config, char** argv, std::string const& installed, Stamp candidate,
				std::move_only_function<void() noexcept>& release)
			{
				auto exited = exit_status(pid);
				if (!exited) return std::unexpected(exited.error());
				if (!*exited)
				{
					if (Clock::now() >= deadline) return fail(Errc::cancelled, "validation timed out");
					return {};
				}
				pid = 0;
				char answer[256];
				auto n = ::read(reply.get(), answer, sizeof(answer));
				if (**exited || n <= 0 || std::string_view(answer, n) != detail::ready(config))
					return fail(Errc::invalid, "candidate rejected checkpoint");
				auto hash = digest(image.get(), candidate);
				if (!hash || *hash != original || Stamp::at(installed.c_str()) != candidate)
					return fail(Errc::invalid, "candidate changed during validation");

				auto handoff = std::string(config.handoff_env) + "=" + std::to_string(checkpoint.get());
				std::vector<char*> env;
				for (auto p = environ; *p; ++p) env.push_back(*p);
				env.push_back(handoff.data());
				env.push_back(nullptr);
				if (::lseek(checkpoint.get(), 0, SEEK_SET) < 0 || ::fcntl(checkpoint.get(), F_SETFD, 0) < 0)
					return fail(Errc::io, "pass checkpoint", errno);
				if (release) release();
				std::fprintf(stderr, "%s: reload.exec\n", config.application);
				::fexecve(image.get(), argv, env.data());
				return fail(Errc::io, "execute replacement", errno);
			}
		};
	} // namespace

	Result<std::string> const& installed_executable()
	{
		static const auto image = installation_path();
		return image;
	}

	struct Lifetime::State
	{
		Replacement config;
		char** argv;
		std::optional<ProcessId> game;
		Fd pidfd, changes;
		StopSignals signals;
		std::string installed;
		std::optional<Stamp> running, observed, staged;
		std::optional<Probe> probe;
		std::move_only_function<void() noexcept> release;
		Clock::time_point scan{};

		State(Replacement cfg, char** args) : config(cfg), argv(args) {}

		void monitor(std::string path)
		{
			installed = std::move(path);
			running = observed = Stamp::at("/proc/self/exe");
			auto directory = installed.substr(0, installed.rfind('/'));
			changes = Fd(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
			if (changes.get() >= 0 && ::inotify_add_watch(changes.get(), directory.c_str(),
										  IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_MOVE_SELF | IN_DELETE_SELF) < 0)
				changes = Fd{};
			std::fprintf(stderr, "%s: reload.watching %s\n", config.application, installed.c_str());
		}

		void refresh()
		{
			if (installed.empty() || probe) return;
			if (changes.get() >= 0)
			{
				char events[8192];
				if (::read(changes.get(), events, sizeof(events)) > 0) scan = {};
			}
			if (scan > Clock::now()) return;
			// A symlink above the directory can change without notifying its watch.
			scan = Clock::now() + (changes.get() < 0 ? 1s : 5s);
			auto version = Stamp::at(installed.c_str());
			if (version == observed) return;
			observed = version;
			staged = version == running ? std::nullopt : version;
			if (staged) std::fprintf(stderr, "%s: reload.pending\n", config.application);
		}

		Status validate(std::string_view state)
		{
			auto sealed = detail::seal(config, installed, game, state);
			if (!sealed) return std::unexpected(sealed.error());
			return probe.emplace().begin(installed, *staged, std::move(*sealed));
		}
	};

	Lifetime::Lifetime(std::unique_ptr<State> state) : state_(std::move(state)) {}
	Lifetime::~Lifetime() = default;

	Result<std::unique_ptr<Lifetime>> Lifetime::start(
		Replacement config, char** argv, char** command, std::optional<Resume> const& prior)
	{
		auto active = config.enabled();
		if (!active) return std::unexpected(active.error());
		auto s = std::make_unique<State>(config, argv);
		auto listen = s->signals.listen();
		if (!listen) return std::unexpected(listen.error());
		if (*active)
		{
			auto path = prior ? Result<std::string>(prior->installed) : installed_executable();
			if (!path) return std::unexpected(path.error());
			s->monitor(std::move(*path));
		}
		if (prior)
		{
			if (command && !prior->child) return fail(Errc::invalid, "missing reload child");
			s->game = prior->child;
		}
		else if (command)
		{
			auto launched = spawn_game(command, s->signals.previous());
			if (!launched) return std::unexpected(launched.error());
			auto child = identify(*launched, ::getpid());
			if (!child) return std::unexpected(child.error());
			s->game = *child;
		}
		if (s->game)
		{
			s->pidfd = Fd(::pidfd_open(s->game->pid, 0));
			if (s->pidfd.get() < 0) return fail(Errc::io, "open game pidfd", errno);
		}
		if (prior) std::fprintf(stderr, "%s: reload.resumed\n", config.application);
		return std::unique_ptr<Lifetime>(new Lifetime(std::move(s)));
	}

	std::optional<ProcessId> Lifetime::child() const
	{
		return state_->game;
	}
	bool Lifetime::pending() const
	{
		return state_->staged.has_value();
	}
	bool Lifetime::admitting() const
	{
		return !state_->probe;
	}

	void Lifetime::before_exec(std::move_only_function<void() noexcept> release)
	{
		state_->release = std::move(release);
	}

	void Lifetime::watch(Poll& poll, std::optional<Clock::time_point>& until) const
	{
		auto& s = *state_;
		(void)poll.add(s.signals.fd());
		if (s.game) (void)poll.add(s.pidfd.get());
		if (s.installed.empty()) return;
		if (!s.probe && s.changes.get() >= 0) (void)poll.add(s.changes.get());
		if (s.probe) (void)poll.add(s.probe->process.get());
		auto next = s.probe ? s.probe->deadline : s.scan;
		if (!until || next < *until) until = next;
	}

	Result<std::optional<int>> Lifetime::advance(std::optional<std::string_view> checkpoint)
	{
		auto& s = *state_;
		for (;;)
		{
			if (s.game)
			{
				auto code = exit_status(s.game->pid);
				if (!code || *code) return code;
			}
			auto stop = s.signals.exit_status();
			if (!stop || *stop) return stop;
			s.refresh();
			if (!s.staged || !checkpoint) return std::nullopt;
			auto step = admitting() ? s.validate(*checkpoint) :
			                          s.probe->advance(s.config, s.argv, s.installed, *s.staged, s.release);
			if (!step)
			{
				std::fprintf(stderr, "%s: reload.failed %.*s\n", s.config.application,
					int(step.error().operation.size()), step.error().operation.data());
				s.probe.reset();
				s.staged.reset();
				s.scan = {};
				return std::nullopt;
			}

			// Once sealed, the owner cannot accept commands or move a cursor.
			// Wait only on lifetime events until exec, rejection or shutdown.
			Poll poll;
			std::optional<Clock::time_point> until;
			watch(poll, until);
			if (auto ok = poll.wait(until); !ok) return std::unexpected(ok.error());
		}
	}

} // namespace retinue::session
