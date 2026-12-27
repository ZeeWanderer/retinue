module;

#include <atomic>
#include <expected>
#include <memory>
#include <optional>
#include <utility>

export module retinue.operation;
export import retinue.compute;
export import retinue.loop;

export namespace retinue::session
{
	// One submitted result per owner. Reset detaches the mailbox before the
	// next generation can start; workers never hold the session itself.
	template <class T>
	class Operation
	{
		struct Mailbox
		{
			explicit Mailbox(Wake signal) : wake(std::move(signal)) {}
			Wake wake;
			std::optional<Result<T>> result;
			std::atomic<bool> ready{};
		};
		std::shared_ptr<Mailbox> mailbox_;
		std::optional<compute::Submission> pending_;

	public:
		Operation() = default;
		Operation(Operation const&) = delete;
		~Operation()
		{
			reset();
		}

		bool busy() const
		{
			return pending_.has_value();
		}
		Status open()
		{
			if (mailbox_) return {};
			auto wake = Wake::open();
			if (!wake) return std::unexpected(wake.error());
			mailbox_ = std::make_shared<Mailbox>(std::move(*wake));
			return {};
		}
		int fd() const
		{
			return mailbox_ ? mailbox_->wake.fd() : -1;
		}
		void cancel()
		{
			if (pending_) pending_->stop.request_stop();
		}
		void reset()
		{
			cancel();
			pending_.reset();
			mailbox_.reset();
		}
		void watch(Poll& poll) const
		{
			if (pending_) (void)poll.add(fd());
		}

		Status start(compute::Executor& executor, compute::Graph graph, compute::Product<T> output)
		{
			if (busy()) return fail(Errc::invalid, "operation already pending");
			if (auto ok = open(); !ok) return ok;
			auto launched = std::move(graph).submit(executor, output,
				[out = mailbox_](Result<T> result) noexcept
				{
					out->result.emplace(std::move(result));
					out->ready.store(true, std::memory_order_release);
					(void)out->wake.notify();
				});
			if (!launched) return std::unexpected(launched.error());
			pending_ = std::move(*launched);
			return {};
		}

		std::optional<Result<T>> take()
		{
			if (!pending_) return {};
			auto notified = mailbox_->wake.consume();
			if (notified && !*notified) return {};
			if (!notified || !mailbox_->ready.exchange(false, std::memory_order_acquire))
			{
				reset();
				if (!notified) return std::unexpected(notified.error());
				return fail(Errc::invalid, "completion without product");
			}
			pending_.reset();
			auto result = std::move(mailbox_->result);
			mailbox_->result.reset();
			return result;
		}
	};
} // namespace retinue::session
