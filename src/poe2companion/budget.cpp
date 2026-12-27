module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

module retinue.poe2.companion.trade;

namespace retinue::poe2::companion
{
	using namespace std::chrono;

	void TradeBudget::observe(trade::Reply& reply, Time now)
	{
		if (reply.budget_observed_ns <= stamp_) return;
		stamp_ = reply.budget_observed_ns;
		// The local daemon uses the same monotonic clock. The reactor turn can
		// begin just before the peer stamps a reply that's already readable.
		auto received = duration_cast<nanoseconds>(now.time_since_epoch()).count();
		sampled_ = stamp_ < std::uint64_t(received) ? Time{nanoseconds(stamp_)} : now;
		if (sampled_ >= retry_ || !reply.retry_ms) peak_ = 0;
		retry_ = reply.retry_ms ? sampled_ + milliseconds(reply.retry_ms) : Time{};
		peak_ = std::max(peak_, (reply.retry_ms + 999) / 1000);
		windows_ = std::move(reply.windows);
	}

	Quota TradeBudget::display(Time now) const
	{
		if (retry_ > now)
		{
			auto left = ceil<seconds>(retry_ - now).count();
			return {double(left) / peak_, std::uint64_t(left)};
		}
		double usage{};
		for (auto& w : windows_)
			if (sampled_ + milliseconds(w.expires_ms) > now) usage = std::max(usage, w.usage);
		return {usage, 0};
	}

	std::optional<Time> TradeBudget::expiry(Time now) const
	{
		if (retry_ > now) return retry_ - (ceil<seconds>(retry_ - now) - seconds(1));
		// Smaller windows cannot change the displayed maximum until every
		// window at that maximum has expired.
		std::optional<Time> due;
		double peak{};
		for (auto& w : windows_)
		{
			auto end = sampled_ + milliseconds(w.expires_ms);
			if (end <= now || w.usage <= 0 || w.usage < peak) continue;
			if (!due || w.usage > peak || end > *due) due = end;
			peak = w.usage;
		}
		return due;
	}
} // namespace retinue::poe2::companion
