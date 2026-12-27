module;
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	void Tutorial::update(Time now, poe2::state::Snapshot const* snapshot, Completed const& done, bool visible)
	{
		bool game = snapshot && snapshot->scene == "in_game" && snapshot->player && snapshot->player->life != 0 &&
		            snapshot->panels.contains("inventory") && snapshot->panels.at("inventory").has_value();
		bool inventory = game && snapshot->panels.at("inventory") == true;
		bool storage =
			inventory || (game && snapshot->panels.contains("stash") && snapshot->panels.at("stash") == true);
		inventory_seen |= storage;
		waystone &= inventory;
		unsigned level = game ? snapshot->player->level : 0;
		bool town = game && !storage && snapshot->area && snapshot->area->town;
		bool available = visible && game &&
		                 std::ranges::none_of(snapshot->panels, [](auto& entry)
							 { return entry.second == true && entry.first != "inventory" && entry.first != "stash"; });
		constexpr std::array delay{0s, 0s, 2s, 10s, 60s};
		std::array ready{storage && level >= 10, waystone, searches >= 2 && searched && now < *searched + 30s,
			town && !inventory_seen && level >= 10, town && level >= 10 && level <= 64};
		deadline.reset();
		auto wake = [&](Time time)
		{
			if (time > now && (!deadline || time < *deadline)) deadline = time;
		};
		if (expiry && now >= *expiry) active.reset();
		for (unsigned i = 0; i < triggers.size(); ++i)
		{
			auto& t = triggers[i];
			bool eligible = available && ready[i] && !done[i] && !dismissed[i];
			if (!eligible && active == Tip(i)) active.reset();
			if (t.eligible != eligible)
			{
				t.eligible = eligible;
				t.ready.reset();
				// A held inventory is one appearance, even after the cooldown elapses.
				if (eligible && t.count < (i < 2 ? 2u : 1u) && (!t.last || now >= *t.last + 45s))
					t.ready = now + delay[i];
			}
			if (i == unsigned(Tip::market) && t.ready && searched) t.ready = std::max(*t.ready, *searched + delay[i]);
		}
		if (!active)
		{
			expiry.reset();
			for (unsigned i = 0; i < triggers.size(); ++i)
			{
				auto& t = triggers[i];
				if (!t.ready) continue;
				if (*t.ready > now)
				{
					wake(*t.ready);
					continue;
				}
				++t.count;
				t.last = now;
				t.ready.reset();
				active = Tip(i);
				if (*active == Tip::price || *active == Tip::dps) expiry = now + 12s;
				break;
			}
		}
		if (active == Tip::market && searched) wake(*searched + 30s);
		if (expiry) wake(*expiry);
	}

	void Model::dismiss_tip(Tip tip)
	{
		auto index = unsigned(tip);
		if (!files.settings.tips || (*files.settings.tips)[index] || tutorial.dismissed[index]) return;
		// Respect dismissal immediately, including while another save is in flight.
		tutorial.dismissed[index] = seen[index] = true;
		if (tutorial.active == tip)
		{
			tutorial.active.reset();
			tutorial.expiry.reset();
		}
	}

	void Model::save_tips()
	{
		if (saving || save || !files.settings.tips || !std::ranges::contains(seen, true)) return;
		// Schedule once. Dismissals remain available to the next settings write on failure.
		seen = {};
		write(Document::settings);
	}
} // namespace retinue::poe2::companion
