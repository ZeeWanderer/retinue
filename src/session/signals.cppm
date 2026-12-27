module;

#include <cerrno>
#include <csignal>
#include <expected>
#include <optional>
#include <pthread.h>
#include <sys/signalfd.h>
#include <unistd.h>

export module retinue.signals;
import retinue.loop;

export namespace retinue::session
{
	// Install on the event owner before starting any other threads. Stop
	// signals become poll events; children can inherit the original mask.
	class StopSignals
	{
	public:
		StopSignals() = default;
		StopSignals(StopSignals const&) = delete;
		~StopSignals()
		{
			if (previous_) ::pthread_sigmask(SIG_SETMASK, &*previous_, nullptr);
		}

		[[nodiscard]] Status listen()
		{
			if (previous_) return fail(Errc::invalid, "already listening for stop");
			sigset_t mask, previous;
			::sigemptyset(&mask);
			::sigaddset(&mask, SIGINT);
			::sigaddset(&mask, SIGTERM);
			int err = ::pthread_sigmask(SIG_BLOCK, &mask, &previous);
			if (err) return fail(Errc::io, "block stop signals", err);
			previous_ = previous;
			fd_ = Fd(::signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK));
			if (fd_.get() < 0) return fail(Errc::io, "listen for stop", errno);
			return {};
		}

		[[nodiscard]] int fd() const
		{
			return fd_.get();
		}
		[[nodiscard]] sigset_t const& previous() const
		{
			return *previous_;
		}

		[[nodiscard]] Result<std::optional<int>> exit_status() const
		{
			signalfd_siginfo info{};
			auto n = ::read(fd(), &info, sizeof(info));
			if (n == sizeof(info)) return 128 + int(info.ssi_signo);
			if (n < 0 && (errno == EAGAIN || errno == EINTR)) return {};
			return fail(Errc::io, "read stop signal", n < 0 ? errno : 0);
		}

	private:
		Fd fd_;
		std::optional<sigset_t> previous_;
	};
} // namespace retinue::session
