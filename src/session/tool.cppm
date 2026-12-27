module;

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <expected>
#include <fcntl.h>
#include <span>
#include <spawn.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <unistd.h>

export module retinue.tool;
export import retinue.loop;

namespace retinue::session
{
	// Unspecified streams go to /dev/null. The caller owns the child and
	// must reap it even if later setup fails.
	export Result<pid_t> spawn_tool(
		char* const argv[], std::array<int, 3> streams, std::span<int const> pass = {}, char* const* env = environ)
	{
		posix_spawn_file_actions_t actions;
		int err = ::posix_spawn_file_actions_init(&actions);
		if (err) return fail(Errc::io, "tool file actions", err);
		for (auto fd : pass)
			if (!err) err = ::posix_spawn_file_actions_adddup2(&actions, fd, fd);
		for (int i = 0; i < 3 && !err; ++i)
		{
			err = streams[i] < 0 ? ::posix_spawn_file_actions_addopen(&actions, i, "/dev/null", O_RDWR, 0) :
			                       ::posix_spawn_file_actions_adddup2(&actions, streams[i], i);
		}
		pid_t pid{};
		if (!err) err = ::posix_spawn(&pid, argv[0], &actions, nullptr, argv, env);
		::posix_spawn_file_actions_destroy(&actions);
		if (err) return fail(Errc::io, "start external tool", err);
		return pid;
	}

	// For offline commands, not the frame executor or game reactor.
	export Result<int> finish_tool(pid_t pid, std::chrono::seconds timeout)
	{
		Fd child(::pidfd_open(pid, 0));
		Poll poll;
		auto watch = poll.add(child.get());
		bool done = child.get() >= 0 && poll.wait(Poll::Clock::now() + timeout) && poll.readable(watch);
		if (!done) ::kill(pid, SIGKILL);
		int status{};
		pid_t rc;
		do rc = ::waitpid(pid, &status, 0);
		while (rc < 0 && errno == EINTR);
		if (!done) return fail(Errc::io, "tool timeout or wait failure");
		if (rc < 0 || !WIFEXITED(status)) return fail(Errc::io, "external tool terminated");
		return WEXITSTATUS(status);
	}

	export Result<int> run_tool(char* const argv[], std::chrono::seconds timeout,
		std::array<int, 3> streams = {-1, -1, -1}, std::span<int const> pass = {})
	{
		auto process = spawn_tool(argv, streams, pass);
		if (!process) return std::unexpected(process.error());
		return finish_tool(*process, timeout);
	}
} // namespace retinue::session
