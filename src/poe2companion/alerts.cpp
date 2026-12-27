module;
#include <algorithm>
#include <chrono>
#include <limits>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	void LiveInterests::remember(std::string key, LiveSearch search)
	{
		std::erase(keys, key);
		keys.insert(keys.begin(), key);
		labels.insert_or_assign(std::move(key), std::move(search));
		if (keys.size() > 20)
		{
			labels.erase(keys.back());
			keys.pop_back();
		}
	}

	bool Panels::alert(service::LiveSearches const& update, Time now)
	{
		auto& m = model();
		auto& labels = m.interests.labels;
		bool reset = !m.alerts_enabled() || labels.empty() || !update.active || update.gap;
		bool changed = notice_cursor_ != update.cursor;
		notice_cursor_ = update.cursor;
		if (reset)
		{
			if (!notices().empty()) notices.set({});
			return false;
		}
		bool expired = !notices().empty() && notices().back().until <= now;
		if (!changed && !expired) return false;
		bool received = false;
		notices.update(
			[&](std::vector<ListingNotice>& rows)
			{
				auto removed =
					std::erase_if(rows, [&](auto& row) { return row.until <= now || !labels.contains(row.key); });
				if (changed)
					for (auto& batch : update.batches)
					{
						auto label = labels.find(batch.key);
						if (label == labels.end() || !batch.count) continue;
						auto old = std::ranges::find(rows, batch.key, &ListingNotice::key);
						unsigned count = batch.count;
						if (old != rows.end())
						{
							count += std::min(old->count, std::numeric_limits<unsigned>::max() - count);
							rows.erase(old);
						}
						auto& [name, color] = label->second;
						rows.insert(rows.begin(), ListingNotice{batch.key, name, color, count, now + 5s});
						if (rows.size() > 4) rows.pop_back();
						received = true;
					}
				return received || removed != 0;
			});
		if (!received || m.files.settings.alerts != "sound" || (last_sound_ && now - *last_sound_ < 1s)) return false;
		last_sound_ = now;
		return true;
	}
} // namespace retinue::poe2::companion
