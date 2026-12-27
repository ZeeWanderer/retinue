module;

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <poll.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>
#include <utility>
#include <vector>

export module retinue.loop;
export import retinue.result;

export namespace retinue::session
{

	class Fd
	{
	public:
		explicit Fd(int value = -1) : value_(value) {}
		~Fd()
		{
			if (value_ >= 0) ::close(value_);
		}
		Fd(Fd const&) = delete;
		Fd(Fd&& other) noexcept : value_(std::exchange(other.value_, -1)) {}
		Fd& operator=(Fd other) noexcept
		{
			std::swap(value_, other.value_);
			return *this;
		}
		[[nodiscard]] int get() const
		{
			return value_;
		}

	private:
		int value_;
	};

	class Wake
	{
	public:
		[[nodiscard]] static Result<Wake> open()
		{
			int fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
			if (fd < 0) return fail(Errc::io, "eventfd", errno);
			return Wake(fd);
		}
		[[nodiscard]] int fd() const
		{
			return fd_.get();
		}

		[[nodiscard]] Status notify() const noexcept
		{
			std::uint64_t one = 1;
			while (::write(fd(), &one, sizeof(one)) < 0)
			{
				if (errno == EAGAIN) break;
				if (errno != EINTR) return fail(Errc::io, "eventfd signal", errno);
			}
			return {};
		}
		[[nodiscard]] Result<bool> consume() const
		{
			std::uint64_t count;
			while (::read(fd(), &count, sizeof(count)) < 0)
			{
				if (errno == EAGAIN) return false;
				if (errno != EINTR) return fail(Errc::io, "eventfd consume", errno);
			}
			return true;
		}

	private:
		explicit Wake(int fd) : fd_(fd) {}
		Fd fd_;
	};

	// One event owner, a short set of descriptors and a single earliest deadline.
	// No callbacks run inside wait: a prepared Wayland read must be balanced first.
	class Poll
	{
	public:
		using Clock = std::chrono::steady_clock;
		struct Watch
		{
			std::size_t slot;
		};

		void clear()
		{
			items_.clear();
			deadline_.reset();
		}
		void wake_at(Clock::time_point time)
		{
			if (!deadline_ || time < *deadline_) deadline_ = time;
		}
		[[nodiscard]] Watch add(int fd, bool writable = false)
		{
			items_.push_back({fd, short(POLLIN | (writable ? POLLOUT : 0)), 0});
			return {items_.size() - 1};
		}
		[[nodiscard]] bool readable(Watch w) const
		{
			return items_[w.slot].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL);
		}
		[[nodiscard]] bool writable(Watch w) const
		{
			return items_[w.slot].revents & POLLOUT;
		}
		[[nodiscard]] Status wait(std::optional<Clock::time_point> until = {})
		{
			using namespace std::chrono;
			if (deadline_ && (!until || *deadline_ < *until)) until = deadline_;
			deadline_.reset();
			for (;;)
			{
				timespec timeout{};
				if (until)
				{
					auto remaining = *until - Clock::now();
					if (remaining > Clock::duration::zero())
					{
						auto whole = duration_cast<seconds>(remaining);
						timeout = {whole.count(), duration_cast<nanoseconds>(remaining - whole).count()};
					}
				}
				if (::ppoll(items_.data(), items_.size(), until ? &timeout : nullptr, nullptr) >= 0) return {};
				if (errno != EINTR) return fail(Errc::io, "ppoll", errno);
			}
		}

	private:
		std::vector<pollfd> items_;
		std::optional<Clock::time_point> deadline_;
	};

} // namespace retinue::session
