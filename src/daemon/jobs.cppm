module;
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>
#include <vector>
#include <uv.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

export module retinue.daemon.jobs;
import retinue.compute;

export namespace retinue::service
{
	// Domains own their input pins and cancellation. Only this bridge owns the
	// generation's CPU budget and returns completed products to the reactor.
	class Jobs
	{
		using Publish = std::move_only_function<void()>;
		uv_async_t ready_{};
		std::unique_ptr<compute::Executor> pool_;
		std::mutex gate_;
		std::vector<Publish> finished_;
		unsigned pending_{};
		std::uint64_t last_{};
		bool closing_{};
		bool retired_{};

		void post(Publish call)
		{
			std::lock_guard lock(gate_);
			finished_.push_back(std::move(call));
			uv_async_send(&ready_);
		}

		void drain()
		{
			std::vector<Publish> batch;
			{
				std::lock_guard lock(gate_);
				batch.swap(finished_);
			}
			last_ = uv_now(ready_.loop);
			for (auto& publish : batch) publish();
			if (closing_ && !pending_) close();
		}

		void close()
		{
			auto* handle = reinterpret_cast<uv_handle_t*>(&ready_);
			if (ready_.data && !uv_is_closing(handle)) uv_close(handle, nullptr);
		}

	public:
		bool start(uv_loop_t& loop)
		{
			if (uv_async_init(&loop, &ready_, [](uv_async_t* h) { static_cast<Jobs*>(h->data)->drain(); }))
				return false;
			ready_.data = this;
			return true;
		}
		unsigned pending() const
		{
			return pending_;
		}
		void product_retired()
		{
			retired_ = true;
		}
		void expire()
		{
			if (!pending_ && uv_now(ready_.loop) - last_ >= 5000)
			{
				pool_.reset();
#if defined(__GLIBC__)
				// Coalesce product evictions. Neither an active graph nor a
				// periodic idle tick alone should trigger a process-wide trim.
				if (std::exchange(retired_, false)) malloc_trim(0);
#endif
			}
		}
		void stop()
		{
			closing_ = true;
			if (!pending_) close();
		}

		template <class T, class F, class... Inputs>
		compute::Product<T> reactor(compute::Graph& graph, F start, compute::Product<Inputs>... inputs)
		{
			return graph.external<T>(
				[this, start = std::move(start)](
					compute::Completion<T> done, std::stop_token stop, Inputs const&... values) mutable
				{
					post(
						[this, stop, start = std::move(start), done = std::move(done), ... pins = values]() mutable
						{
							if (!closing_ && !stop.stop_requested()) start(std::move(done), pins...);
						});
				},
				inputs...);
		}

		template <class T, class F>
		Result<compute::Submission> submit(compute::Graph graph, compute::Product<T> output, F publish)
		{
			// A graph waiting for a product must not consume that product's
			// admission credit. Bound roots at ingress and scarce resources at issue.
			if (closing_) return fail(Errc::cancelled, "service generation stopped");
			if (!pool_) pool_ = std::make_unique<compute::Executor>(2, 2);
			auto launched = std::move(graph).submit(*pool_, output,
				[this, publish = std::move(publish)](Result<T> result) mutable noexcept
				{
					post(
						[this, publish = std::move(publish), result = std::move(result)]() mutable
						{
							--pending_;
							if (!closing_) publish(std::move(result));
						});
				});
			if (launched) ++pending_;
			return launched;
		}
	};
} // namespace retinue::service
