module;
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <time.h>

export module retinue.daemon.activation;

export namespace retinue::service
{
	// Only managed startup needs the host's sd-daemon ABI. Let libsystemd
	// validate LISTEN_PID (and pidfd identity when supplied) and set CLOEXEC.
	class Activation
	{
		using Listen = int (*)(int);
		using IsUnix = int (*)(int, int, int, char const*, std::size_t);
		using Notify = int (*)(int, char const*);
		using Barrier = int (*)(int, std::uint64_t);
		void* library_{};
		Notify send_{};

	public:
		static constexpr int listener = 3;
		Activation() = default;
		Activation(Activation const&) = delete;
		~Activation()
		{
			if (library_) ::dlclose(library_);
		}
		bool managed() const
		{
			return send_ != nullptr;
		}

		bool quiet_start() const
		{
			// Never consume the request here. A connection racing a quiet exit
			// stays queued on the manager's socket for the next activation.
			pollfd pending{listener, POLLIN, 0};
			return managed() && ::poll(&pending, 1, 0) == 0;
		}

		int retire_idle() const
		{
			// A notify-reload manager verifies our signal mask at READY. Stay
			// alive until it has processed that message even on a quiet login.
			auto barrier = reinterpret_cast<Barrier>(::dlsym(library_, "sd_notify_barrier"));
			if (!barrier || !ready("idle") || barrier(0, 5'000'000) <= 0) return 1;
			stopping();
			return 0;
		}

		bool inherit()
		{
			library_ = ::dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
			if (!library_) return false;
			auto listen = reinterpret_cast<Listen>(::dlsym(library_, "sd_listen_fds"));
			auto is_unix = reinterpret_cast<IsUnix>(::dlsym(library_, "sd_is_socket_unix"));
			send_ = reinterpret_cast<Notify>(::dlsym(library_, "sd_notify"));
			return listen && is_unix && send_ && std::getenv("NOTIFY_SOCKET") && listen(1) == 1 &&
			       is_unix(listener, SOCK_STREAM, 1, nullptr, 0) > 0;
		}

		bool ready(char const* status) const
		{
			if (send_) return send_(0, (std::string("READY=1\nSTATUS=") + status).c_str()) > 0;
			std::puts(status);
			std::fflush(stdout);
			return true;
		}

		bool reloading() const
		{
			if (!send_) return true;
			timespec time{};
			if (::clock_gettime(CLOCK_MONOTONIC, &time)) return false;
			auto stamp = time.tv_sec * 1000000LL + time.tv_nsec / 1000;
			return send_(0, ("RELOADING=1\nMONOTONIC_USEC=" + std::to_string(stamp)).c_str()) > 0;
		}

		void stopping() const
		{
			if (send_) send_(0, "STOPPING=1");
		}
	};
} // namespace retinue::service
