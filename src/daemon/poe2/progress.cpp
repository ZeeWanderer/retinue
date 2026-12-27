module;
#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

module retinue.daemon.poe2.service;
import retinue.operations;

namespace retinue::service::exile
{
	using namespace poe2::state;

	void Totals::sample(std::uint64_t now, Character const& player, bool died)
	{
		if (!start) start = now;
		last.elapsed_ms = now - start;
		if (died) ++last.deaths;
		auto delta = [](std::optional<std::int64_t>& base, auto current) -> std::optional<std::int64_t>
		{
			if (!current) return {};
			if (!base) base = *current;
			return std::int64_t(*current) - *base;
		};
		last.net_xp = delta(xp, player.experience);
		last.net_gold = delta(gold, player.gold);
	}

	void Progress::finish(std::uint64_t now)
	{
		if (!zone_) return;
		// Credit time to the old visit but never charge it the next area's
		// first observed change in currency or XP.
		visit_.last.elapsed_ms = now - visit_.start;
		(zone_->town ? town_ : field_) += visit_.last.elapsed_ms;
		recent_.insert(recent_.begin(), ExileProgress::Visit{std::move(*zone_), visit_.last});
		if (recent_.size() > 12) recent_.pop_back();
		++completed_;
		zone_.reset();
		visit_ = {};
	}

	ExileProgress Progress::advance(std::uint64_t now, Snapshot const& sample, bool died)
	{
		auto& player = *sample.player;
		session_.sample(now, player, died);
		ExileProgress out;
		out.session = session_.last;
		if (sample.area)
		{
			auto same = zone_ == sample.area;
			if (!same)
			{
				finish(now);
				zone_ = sample.area;
			}
			visit_.sample(now, player, same && died);
			out.current = ExileProgress::Visit{*zone_, visit_.last};
		}
		out.recent = recent_;
		out.completed = completed_;
		out.town_ms = town_;
		out.field_ms = field_;
		if (zone_) (zone_->town ? out.town_ms : out.field_ms) += now - visit_.start;

		constexpr std::uint64_t minute = 60000, hour = 60 * minute;
		while (!minutes_.empty() && now - minutes_.front().first > hour) minutes_.pop_front();
		if (!player.experience) return out;
		auto xp = *player.experience;
		if (minutes_.empty() || now - minutes_.back().first >= minute) minutes_.emplace_back(now, xp);
		auto elapsed = now - minutes_.front().first;
		if (elapsed < minute) return out;
		auto low = xp;
		for (auto& sample : minutes_) low = std::min(low, sample.second);
		auto gain = std::uint64_t(xp - low);
		out.xp_per_hour = gain * hour / elapsed;
		if (gain && player.level < experience.size())
		{
			auto remaining = experience[player.level] - xp;
			out.eta_seconds = (remaining * elapsed + gain * 1000 - 1) / (gain * 1000);
		}
		return out;
	}
} // namespace retinue::service::exile
