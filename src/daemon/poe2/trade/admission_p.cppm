module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <uv.h>

module retinue.daemon.poe2.trade.service:admission_p;
import retinue.daemon.http;
import retinue.protocol.poe2.trade;

// Owned by the reactor. Never issue a second trade read before the response
// to the previous one has had a chance to associate routes with a policy.
namespace retinue::service::trade
{
	enum class Route
	{
		metadata,
		search,
		fetch
	};

	// Consumers may finish decoding in any order or be cancelled. Claim the
	// observation on the reactor at publication, once per participating check.
	class Attempt
	{
		bool fresh_{};
		std::shared_ptr<std::set<std::string>> claims_;

	public:
		Attempt() = default; // Cache hit.
		explicit Attempt(std::size_t readers) : fresh_(true)
		{
			if (readers > 1) claims_ = std::make_shared<std::set<std::string>>();
		}
		bool claim(std::string_view check) const
		{
			return fresh_ && (!claims_ || claims_->emplace(check).second);
		}
	};

	struct ProviderResponse
	{
		HttpResponse data;
		Attempt attempt;
	};
	using Reader = std::move_only_function<void(ProviderResponse)>;

	void distribute(std::vector<Reader>& readers, HttpResponse response)
	{
		Attempt attempt(readers.size());
		for (auto& deliver : readers) deliver({response, attempt});
	}

	class Admission
	{
		using Time = std::uint64_t;
		struct Window
		{
			unsigned used, maximum, period;
			Time expires, blocked;
		};
		struct Task
		{
			Route route;
			PublicRead read;
			bool automatic;
			std::vector<Reader> consumers;
		};
		uv_loop_t& loop_;
		Http& http_;
		std::deque<Task> queue_;
		std::array<std::string, 3> policies_{"metadata", "search", "fetch"};
		std::map<std::string, std::vector<Window>> limits_;
		Http::Ticket ticket_{};
		Time blocked_{};
		Time last_observation_{};

		Time delay(Route route) const
		{
			auto now = uv_now(&loop_);
			Time until = blocked_;
			auto it = limits_.find(policies_[unsigned(route)]);
			if (it != limits_.end())
				for (auto& w : it->second)
				{
					until = std::max(until, w.blocked);
					if (w.used >= w.maximum) until = std::max(until, w.expires);
				}
			return std::max(until > now ? until - now : 0, http_.delay(Provider::poe_trade));
		}

		void observe(Route route, HttpResponse const& response)
		{
			auto now = uv_now(&loop_);
			if (response.status == 429 || response.retry_seconds)
				blocked_ = now + Time(1000) * (response.retry_seconds ? response.retry_seconds : 60u);
			auto& id = policies_[unsigned(route)];
			if (!response.policy.empty()) id = response.policy;
			if (!response.limits.empty())
			{
				auto& windows = limits_[id];
				windows.clear();
				for (auto& w : response.limits)
					windows.push_back(
						{w.count, w.maximum, w.period, now + Time(1000) * w.period, now + Time(1000) * w.blocked});
			}
			std::erase_if(limits_, [&](auto& kv) { return std::ranges::find(policies_, kv.first) == policies_.end(); });
		}

		void next()
		{
			while (!ticket_ && !queue_.empty())
			{
				auto& task = queue_.front();
				Reply budget;
				annotate(budget);
				bool reserved =
					task.automatic && (budget.retry_ms || std::ranges::any_of(budget.windows,
															  [](auto& window) { return window.usage >= 0.75; }));
				if (reserved || delay(task.route))
				{
					HttpResponse blocked;
					blocked.status = reserved ? 409 : 429;
					publish(std::move(blocked));
					continue;
				}
				ticket_ = http_.read(task.read,
					[this](HttpResponse response)
					{
						ticket_ = 0;
						observe(queue_.front().route, response);
						publish(std::move(response));
						next();
					});
				if (!ticket_)
				{
					publish({});
					continue;
				}
				// Charge known windows on issue as well as reconciling on reply:
				// a network failure need not mean the request never arrived.
				auto now = uv_now(&loop_);
				for (auto& w : limits_[policies_[unsigned(task.route)]])
				{
					if (w.expires <= now)
					{
						w.used = 0;
						w.expires = now + Time(1000) * w.period;
					}
					if (w.used < w.maximum) ++w.used;
				}
			}
		}
		void publish(HttpResponse r)
		{
			auto readers = std::move(queue_.front().consumers);
			queue_.pop_front();
			distribute(readers, std::move(r));
		}

	public:
		Admission(uv_loop_t& loop, Http& http) : loop_(loop), http_(http) {}
		void annotate(Reply& reply)
		{
			using namespace std::chrono;
			// Two connections can receive reactor completions in either order.
			auto stamp = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
			last_observation_ = std::max(last_observation_ + 1, Time(stamp));
			reply.budget_observed_ns = last_observation_;
			reply.windows.clear();
			auto now = uv_now(&loop_);
			reply.retry_ms = std::max(delay(Route::search), delay(Route::fetch));
			std::set<std::string> seen;
			for (auto group : {Route::search, Route::fetch})
			{
				auto& id = policies_[unsigned(group)];
				if (!seen.emplace(id).second) continue;
				auto it = limits_.find(id);
				if (it == limits_.end()) continue;
				for (auto& w : it->second)
					if (w.expires > now && w.used)
						reply.windows.push_back({std::min(1.0, double(w.used) / w.maximum), w.expires - now});
			}
		}
		void promote(std::string const& url, std::string const& body)
		{
			for (auto& task : queue_)
				if (task.read.url == url && task.read.json == body) task.automatic = false;
		}
		void read(Route route, PublicRead read, bool automatic, Reader done)
		{
			for (auto& task : queue_)
			{
				if (task.read.url != read.url || task.read.json != read.json) continue;
				task.automatic &= automatic;
				task.consumers.push_back(std::move(done));
				return;
			}
			if (queue_.size() >= 32) return done({{}, Attempt(1)});
			auto& task = queue_.emplace_back(route, std::move(read), automatic, std::vector<Reader>{});
			task.consumers.push_back(std::move(done));
			next();
		}
		void stop()
		{
			http_.cancel(ticket_);
			queue_.clear();
		}
	};
} // namespace retinue::service::trade
