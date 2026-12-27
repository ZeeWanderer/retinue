module;
#include <algorithm>
#include <cstdint>
#include <map>
#include <expected>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <blake3.h>
#include <vector>
#include <uv.h>

export module retinue.daemon.products;
import retinue.compute;
import retinue.daemon.jobs;

export namespace retinue::service
{
	// A cursor identifies source content, not its allocation. Zero is the
	// unobserved sentinel; provider integrity checks precede this local identity.
	std::uint64_t content_revision(std::string_view bytes)
	{
		blake3_hasher hasher;
		blake3_hasher_init(&hasher);
		blake3_hasher_update(&hasher, bytes.data(), bytes.size());
		std::uint64_t result{};
		blake3_hasher_finalize(&hasher, reinterpret_cast<unsigned char*>(&result), sizeof(result));
		return result ? result : 1;
	}

	// The producer runs only if a dependent graph reaches this edge. Each
	// consumer gets a pin, never the mutable state of another graph.
	template <class Pin>
	class ProductSource
	{
		using Load = std::function<compute::Product<Pin>(compute::Graph&)>;
		uv_loop_t& loop_;
		Jobs& jobs_;
		Load load_, recover_;
		std::uint64_t lifetime_, valid_until_{}, last_use_{}, retry_{};
		std::optional<Pin> current_;
		std::optional<compute::Submission> loading_;
		using Waiters = std::vector<compute::Completion<Pin>>;
		using Publish = std::function<void(Pin const&, Pin const*)>;
		Publish accepted_;
		struct Refresh
		{
			Load load;
			Publish publish;
			Waiters waiters;
			unsigned scope;
		};
		enum class Attempt
		{
			normal,
			local,
			refresh
		};
		std::vector<Refresh> refreshes_;
		Waiters waiters_;
		std::map<unsigned, std::uint64_t> refresh_retry_;
		Refresh take_refresh()
		{
			auto next = std::move(refreshes_.front());
			refreshes_.erase(refreshes_.begin());
			return next;
		}
		bool stopped_{}, obsolete_{};

		void complete(Result<Pin> result, Attempt attempt)
		{
			loading_.reset();
			if (stopped_) return;
			last_use_ = uv_now(&loop_);
			// A dependency changed while this projection was in flight. Rejoin
			// its readers on the new generation instead of publishing stale data.
			if (std::exchange(obsolete_, false)) return pump();
			bool strict = attempt == Attempt::refresh;
			auto refresh = strict ? std::optional(take_refresh()) : std::nullopt;
			if (result)
			{
				auto prior = std::exchange(current_, *result);
				retry_ = 0;
				valid_until_ = last_use_ + lifetime_;
				if (accepted_) accepted_(*current_, prior ? &*prior : nullptr);
				if (refresh) refresh->publish(*current_, prior ? &*prior : nullptr);
			}
			else if (strict) refresh_retry_[refresh->scope] = last_use_ + 10000;
			else if (attempt == Attempt::normal) retry_ = last_use_ + 10000;

			if (refresh)
				for (auto& reader : refresh->waiters) reader(result);
			if (result || !strict)
			{
				auto batch = std::exchange(waiters_, {});
				for (auto& reader : batch) reader(result);
			}
			pump();
		}

		void pump()
		{
			if (loading_ || stopped_) return;
			auto now = uv_now(&loop_);
			std::erase_if(refresh_retry_, [now](auto& entry) { return entry.second <= now; });
			while (!refreshes_.empty() && (now < retry_ || refresh_retry_.contains(refreshes_.front().scope)))
			{
				auto failed = take_refresh();
				for (auto& reader : failed.waiters) reader(fail(Errc::io, "source unavailable"));
			}
			if (refreshes_.empty() && waiters_.empty()) return;
			auto attempt = !refreshes_.empty()                     ? Attempt::refresh :
			               now < retry_ || !refresh_retry_.empty() ? Attempt::local :
			                                                         Attempt::normal;
			if (attempt == Attempt::local && !recover_) return complete(fail(Errc::io, "source unavailable"), attempt);
			compute::Graph graph;
			auto& loader = !refreshes_.empty() ? refreshes_.front().load : attempt == Attempt::local ? recover_ : load_;
			auto product = loader(graph);
			auto job = jobs_.submit(
				std::move(graph), product, [this, attempt](Result<Pin> pin) { complete(std::move(pin), attempt); });
			if (job) loading_ = std::move(*job);
			else complete(std::unexpected(job.error()), attempt);
		}

	public:
		// Use from the reactor when a preceding product determines which
		// source to join (for example, a versioned manifest entry).
		void join(compute::Completion<Pin> done)
		{
			if (stopped_) return;
			last_use_ = uv_now(&loop_);
			if (current_ && last_use_ < valid_until_) return done(*current_);
			waiters_.push_back(std::move(done));
			pump();
		}

		ProductSource(uv_loop_t& loop, Jobs& jobs, std::uint64_t lifetime, Load load, Load recover = {})
			: loop_(loop), jobs_(jobs), load_(std::move(load)), recover_(std::move(recover)), lifetime_(lifetime)
		{
		}
		// Observe accepted generations, including normal loads and local recovery, never idle eviction.
		void on_publish(Publish observer)
		{
			accepted_ = std::move(observer);
		}
		ProductSource(ProductSource const&) = delete;
		ProductSource& operator=(ProductSource const&) = delete;
		compute::Product<Pin> acquire(compute::Graph& graph)
		{
			last_use_ = uv_now(&loop_);
			if (current_ && last_use_ < valid_until_) return graph.input(*current_);
			return jobs_.reactor<Pin>(graph, [this](auto done) { join(std::move(done)); });
		}
		compute::Product<Pin> acquire_if(compute::Graph& graph, compute::Product<bool> needed)
		{
			return jobs_.reactor<Pin>(
				graph,
				[this](auto done, bool use)
				{
					if (!use) return done(Pin{});
					join(std::move(done));
				},
				needed);
		}
		// Optional labels may fall back to canonical IDs. Do not turn a cancelled
		// graph into a successful read, or change the source's normal retry policy.
		compute::Product<Pin> optional(compute::Graph& graph)
		{
			return jobs_.reactor<Pin>(graph,
				[this](auto done)
				{
					join(compute::Completion<Pin>(
						[done = std::move(done)](Result<Pin> result) mutable
						{
							if (!result && result.error().code != Errc::cancelled) done(Pin{});
							else done(std::move(result));
						}));
				});
		}
		// A cache hit or offline recovery cannot acknowledge an explicit check.
		// Only one producer writes the disk cache, even across both request kinds.
		void revalidate(compute::Completion<Pin> done, Load load, Publish publish, unsigned scope = 0)
		{
			if (stopped_) return;
			// A manifest check cannot satisfy a request that also verifies the files.
			auto entry = std::ranges::find(refreshes_, scope, &Refresh::scope);
			auto& request = entry != refreshes_.end() ?
			                    *entry :
			                    refreshes_.emplace_back(std::move(load), std::move(publish), Waiters{}, scope);
			request.waiters.push_back(std::move(done));
			pump();
		}

		compute::Product<Pin> revalidate(compute::Graph& graph, Load load, Publish publish, unsigned scope = 0)
		{
			return jobs_.reactor<Pin>(graph,
				[this, scope, load = std::move(load), publish = std::move(publish)](auto done) mutable
				{ this->revalidate(std::move(done), std::move(load), std::move(publish), scope); });
		}
		void invalidate()
		{
			current_.reset();
			obsolete_ = loading_.has_value();
			retry_ = 0;
		}
		bool retire(std::uint64_t idle = 60000)
		{
			if (uv_now(&loop_) - last_use_ < idle) return false;
			if (current_) jobs_.product_retired();
			current_.reset();
			return !loading_ && refreshes_.empty() && waiters_.empty();
		}
		void stop()
		{
			stopped_ = true;
			waiters_.clear();
			refreshes_.clear();
			if (loading_) loading_->stop.request_stop();
			current_.reset();
		}
	};
} // namespace retinue::service
