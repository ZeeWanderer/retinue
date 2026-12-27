module;

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <mutex>
#include <optional>
#include <utility>

export module retinue.inbox;
export import retinue.loop;

export namespace retinue::session
{
	struct Backlog
	{
		std::size_t items{}, bytes{}, peak_items{}, peak_bytes{};
		std::uint64_t dropped_items{}, dropped_bytes{};
	};

	// For sampled observations only. Commands and input edges cannot be dropped.
	template <class T>
	class Inbox
	{
		struct Item
		{
			T value;
			std::size_t bytes;
		};
		Wake ready_;
		std::size_t item_limit_, byte_limit_;
		mutable std::mutex lock_;
		std::deque<Item> items_;
		Backlog stats_;
		std::optional<Poll::Clock::time_point> started_;
		std::optional<Error> terminal_;

		void pop()
		{
			stats_.bytes -= items_.front().bytes;
			--stats_.items;
			items_.pop_front();
		}

	public:
		Inbox(Wake wake, std::size_t items, std::size_t bytes)
			: ready_(std::move(wake)), item_limit_(items), byte_limit_(bytes)
		{
		}

		int fd() const
		{
			return ready_.fd();
		}

		void connected()
		{
			std::lock_guard guard(lock_);
			started_ = Poll::Clock::now();
			(void)ready_.notify();
		}
		void fail(Error error)
		{
			std::lock_guard guard(lock_);
			terminal_ = error;
			(void)ready_.notify();
		}
		void push(T value, std::size_t bytes)
		{
			std::lock_guard guard(lock_);
			if (terminal_) return;
			if (!item_limit_ || bytes > byte_limit_)
			{
				++stats_.dropped_items;
				stats_.dropped_bytes += bytes;
				return;
			}
			bool empty = items_.empty();
			while (stats_.items >= item_limit_ || bytes > byte_limit_ - stats_.bytes)
			{
				stats_.dropped_bytes += items_.front().bytes;
				++stats_.dropped_items;
				pop();
			}
			items_.push_back({std::move(value), bytes});
			stats_.bytes += bytes;
			++stats_.items;
			stats_.peak_items = std::max(stats_.items, stats_.peak_items);
			stats_.peak_bytes = std::max(stats_.bytes, stats_.peak_bytes);
			if (empty) (void)ready_.notify();
		}
		Result<std::optional<Poll::Clock::time_point>> started() const
		{
			std::lock_guard guard(lock_);
			if (!started_ && terminal_) return std::unexpected(*terminal_);
			return started_;
		}
		Result<std::optional<T>> next()
		{
			std::lock_guard guard(lock_);
			if (terminal_ && items_.empty()) return std::unexpected(*terminal_);
			std::optional<T> item;
			if (!items_.empty())
			{
				item.emplace(std::move(items_.front().value));
				pop();
			}
			// Reset readiness under the same lock as enqueue to avoid lost wakes.
			if (items_.empty() && !terminal_) (void)ready_.consume();
			return item;
		}
		Backlog stats() const
		{
			std::lock_guard guard(lock_);
			return stats_;
		}
	};
} // namespace retinue::session
