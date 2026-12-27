module;
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

export module retinue.wfgui.examples;
import retinue.wfgui.app;

export namespace retinue::wfgui
{
	DesktopState example(Page page, unsigned category, unsigned sets = 1)
	{
		DesktopState data;
		if (page == Page::settings)
		{
			data.storage.value = std::make_shared<service::ArtworkUsage const>(
				1, 1200, 47380011, std::nullopt, service::Game::warframe, "Warframe image storage", 1200);
			data.thumbnails.value = std::make_shared<service::ArtworkUsage const>(
				0, 600, 11845002, std::nullopt, std::nullopt, "Warframe thumbnails", 600);
		}
		auto arsenal = std::make_shared<service::Arsenal>();
		arsenal->version = "Sample data";
		arsenal->observed = arsenal->equipment_observed = true;
		arsenal->profile.emplace();
		arsenal->profile->name = "Tenno";
		arsenal->profile->level = 18;
		auto progress = std::make_shared<service::MasterySummary>();
		progress->arsenal = arsenal->cursor;
		progress->rank.emplace(64500, 92500);
		progress->chart.emplace(155, 108, 13, 9, 169, 13, 1);
		progress->railjack = 38;
		progress->duviri = 31;
		data.mastery.value = std::move(progress);
		arsenal->profile->credits = 1520000;
		arsenal->profile->platinum = 102;
		auto catalog = std::make_shared<service::RelicSelection>();
		auto values = std::make_shared<service::Appraisals>();
		values->scope = page == Page::mastery ? service::AppraisalScope::mastery :
		                category == 5         ? service::AppraisalScope::sets :
		                                        service::AppraisalScope::stacks;
		catalog->observed = catalog->planner = true;
		constexpr std::array names{"Ash", "Atlas", "Banshee", "Baruuk", "Caliban", "Chroma", "Cyte-09", "Dagath",
			"Dante", "Ember", "Equinox", "Excalibur", "Frost", "Gara", "Garuda", "Gauss", "Grendel", "Gyre", "Harrow",
			"Hildryn", "Hydroid", "Inaros", "Ivara", "Khora"};
		for (unsigned i = 0; i < names.size() * sets; ++i)
		{
			auto& item = arsenal->items.emplace_back();
			item.id = std::to_string(i);
			item.name = names[i % names.size()];
			if (i >= names.size()) item.name += " " + std::to_string(1 + i / names.size());
			item.rank_limit = 30;
			item.mastery_per_rank = 200;
			item.rank = i % 3 ? 7 : 30;
			item.owned = i % 2;
			item.category = "Warframes";
			item.prime = i % 2;
			item.complete_sets = i % 4;
			item.relic_probability = i % 4 ? 0 : .082;
			if (item.prime) item.name += " Prime";
			if (page == Page::mastery && !item.owned && item.rank < item.rank_limit)
			{
				auto& value = values->items.emplace_back();
				value.item = item.id;
				value.platinum = 17 + i;
			}
			auto& row = catalog->items.emplace_back();
			row.item = item.id;
			row.name = "Lith A" + item.id + " Relic";
			row.vaulted = i % 2 != 0;
			row.owned = 5;
			row.platinum = 12;
			row.ducats = 32;
			row.refinements = {{item.id + "b", "Intact", 3, 7, 20, .05, .12},
				{item.id + "s", "Exceptional", 0, 8, 22, 4. / 75, 10. / 75},
				{item.id + "g", "Flawless", 1, 10, 28, .04, .08}, {item.id + "r", "Radiant", 1, 12, 32}};
			row.all_equipment = item.owned || item.rank == item.rank_limit;
			for (auto part : {"Neuroptics", "Chassis", "Systems", "Blueprint"})
			{
				auto id = item.id + part;
				auto label = item.name + " " + part;
				item.components.push_back(
					{id, label, {}, {}, 1, unsigned(i % 4), 0, unsigned(i % 4 != 0), {}, .535, true});
				arsenal->stacks.push_back({id, label, "Components", {}, {}, unsigned(i + 1)});
				if (page == Page::inventory && !category)
				{
					auto& value = values->items.emplace_back();
					value.item = id;
					value.name = label;
					value.slug = "preview";
					value.platinum = 4 + i;
					if (i % 3) value.bid = 2 + i;
					value.ducats = 15;
					value.mastered = item.rank >= item.rank_limit;
					value.vaulted = item.prime && i % 3 != 0;
				}
				row.rewards.push_back(
					{label, {}, id, {}, "Uncommon", 15, unsigned(i % 3), 15, 5, false, item.id, row.all_equipment, 1});
			}
			if (page == Page::inventory && category == 5 && item.prime)
			{
				auto& set = values->items.emplace_back();
				set.item = item.id;
				set.slug = "preview_set";
				set.name = item.name + " Set";
				set.sets = i % 3;
				set.mastered = item.rank >= item.rank_limit;
				set.vaulted = i % 3 != 0;
				set.platinum = 30 + i;
				set.ducats = 120;
				for (auto& part : item.components)
					set.components.emplace_back(
						part.id, "preview", part.name, "", 1, *set.sets + set.components.size());
			}
			row.rewards.push_back(
				{"Blade", {}, "blade", {}, "Rare", 10, 1, 100, 15, false, item.id, row.all_equipment, 2});
			row.all_parts = false;
			row.missing_for_mastery = *row.all_equipment ? 0 : (i % 3 ? 1 : 5);
			row.rewards.push_back({"Forma Blueprint", {}, {}, {}, "Common", 30, 0, 0, {}, true});
		}
		data.arsenal.value = arsenal;
		if (page == Page::inventory && ranked_tab(category))
		{
			auto rows = std::make_shared<service::UpgradeInventory>();
			rows->arcanes = category == 3;
			rows->loadouts_observed = true;
			rows->cursor = arsenal->upgrades = {1, 1};
			auto name = rows->arcanes ? "Arcane Energize" : "Serration";
			auto cap = rows->arcanes ? 5u : 10u;
			rows->items = {{"a#0", "a", name, {}, 17, 0, cap, {}},
				{"a#max", "a", name, {}, 1, cap, cap, {"Atlas Prime"}}, {"a#3", "a", name, {}, 2, 3, cap, {}}};
			values->scope = service::AppraisalScope::upgrades;
			values->items.clear();
			for (auto& item : rows->items)
			{
				auto& entry = values->items.emplace_back();
				entry.item = item.id;
				entry.slug = rows->arcanes ? "arcane_energize" : "serration";
				entry.platinum = 3 + *item.rank * 4;
				entry.bid = 1 + *item.rank * 3;
			}
			data.upgrades.value = std::move(rows);
		}
		data.appraisals.value = values;
		for (auto& row : values->items)
			data.estimates.emplace(row.item, std::shared_ptr<service::Appraisals::Row const>(values, &row));
		data.relics.value = catalog;
		data.account.value = std::make_shared<service::MarketAccount>();
		data.notifications.value = std::make_shared<service::Notifications>(
			service::Notifications{{1, 1}, service::Mode::session, {{"all", "Capture", "all", "lith"}}});
		data.groups.value = std::make_shared<service::Builds>();
		auto calendar = std::make_shared<service::Calendar>();
		auto fissures = std::make_shared<service::Fissures>();
		using namespace std::chrono;
		auto now = std::uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
		auto after = [now](seconds duration)
		{
			return now + duration_cast<milliseconds>(duration).count();
		};
		calendar->items = {{"earth", "cycle", "Earth", "night", {}, now, after(1h + 55min)},
			{"cetus", "cycle", "Cetus", "day", {}, now, after(36min + 37s)},
			{"vallis", "cycle", "Vallis", "warm", {}, now, after(145s)},
			{"cambion", "cycle", "Cambion", "fass", {}, now, after(36min + 37s)},
			{"baro", "baro", "Baro Ki'Teer", "upcoming", "Larunda Relay", after(47h), after(95h)},
			{"resurgence", "resurgence", "Prime Resurgence", "active", {}, now, after(21 * 24h)}};
		fissures->items = {{"1", "Lith", "Capture", "Hepit (Void)", {}, after(452s), false},
			{"2", "Lith", "Mobile Defense", "Spear (Mars)", {}, after(1224s), true},
			{"3", "Meso", "Survival", "Ani (Void)", {}, after(1329s), false},
			{"4", "Neo", "Excavation", "Despina (Neptune)", {}, after(1491s), true},
			{"5", "Axi", "Interception", "Xini (Eris)", {}, after(2565s), false},
			{"6", "Requiem", "Exterminate", "Dakata (Kuva Fortress)", {}, after(58min), false},
			{"7", "Omnia", "Void Cascade", "Tuvul Commons (Zariman)", {}, after(68min), true}};
		data.calendar.value = calendar;
		data.fissures.value = fissures;
		return data;
	}

	void example_orders(DesktopState& data)
	{
		auto account = std::make_shared<service::MarketAccount>();
		account->account = "demo";
		account->name = "Tenno";
		account->orders = {{"1", "serration", service::OrderSide::sell, 4, 12, true, 0, {}, {}, {}, 3, {}},
			{"2", "serration", service::OrderSide::sell, 84, 1, false, 10, {}, {}, {}, {}, {}},
			{"3", "lith", service::OrderSide::buy, 6, 20, true, {}, {}, {}, {}, 2, "radiant"},
			{"4", "anasa", service::OrderSide::buy, 12, 3, true, {}, {}, 2, 2, {}, {}}};
		auto items = std::make_shared<OrderItems>();
		auto& mod = (*items)["serration"];
		mod.slug = "serration";
		mod.item.item_id = "serration";
		mod.item.name = "Serration";
		mod.item.limits.rank = 10;
		mod.item.bulk_tradable = true;
		mod.category = service::OrderCategory::mods;
		mod.by_rank.resize(11);
		mod.by_rank[0] = 8;
		mod.by_rank[10] = 1;
		auto& relic = (*items)["lith"];
		relic.slug = "lith_a1_relic";
		relic.item.item_id = "lith";
		relic.item.name = "Lith A1 Relic";
		relic.category = service::OrderCategory::relics;
		relic.item.subtypes = {"intact", "exceptional", "flawless", "radiant"};
		relic.item.bulk_tradable = true;
		auto& sculpture = (*items)["anasa"];
		sculpture.slug = "ayatan_anasa_sculpture";
		sculpture.item.item_id = "anasa";
		sculpture.item.name = "Ayatan Anasa Sculpture";
		sculpture.item.limits.amber_stars = 2;
		sculpture.item.limits.cyan_stars = 2;
		data.comparisons = std::make_shared<Comparisons const>(Comparisons{{"1", 4}, {"2", 82}, {"3", 6}, {"4", {}}});
		data.account.value = std::move(account);
		data.order_items.value = std::move(items);
		data.presence.value = std::make_shared<service::MarketPresence>();
	}

	void example_book(Workbench& w, DesktopState& data, bool search)
	{
		auto book = std::make_shared<service::PublicBook>();
		auto entry = data.order_items.value->find("serration");
		if (entry == data.order_items.value->end()) return;
		book->item = entry->second.item;
		service::MarketVariant unranked{};
		unranked.rank = 0;
		for (unsigned i = 0; i < 20; ++i)
		{
			book->sell.push_back(
				{"Tenno " + std::to_string(i + 1), i % 3 ? "ingame" : "online", 12 + i, 3 + i, 1, unranked});
		}
		book->buy.push_back({"Buyer", "ingame", 10, 6, 3, unranked});
		w.prices({"serration", book->item.name, "serration", {}, unranked});
		data.book_item = std::make_shared<service::ListingInfo const>(book->item);
		data.book.value = std::make_shared<service::Sale const>(service::Sale{"serration", 12, 60000, book});
		if (search)
		{
			w.lookup.text.set("Se");
			w.lookup.request(false);
			data.matches.value = std::make_shared<MarketLookup::Rows>(
				MarketLookup::Rows{{"serration", "Serration", {}}, {"heavy_serration", "Heavy Serration", {}}});
		}
	}

	void example_plan(PlanModel& m, bool stats)
	{
		auto group = std::make_shared<BuildGroup>();
		group->info = {"demo", 3, "Survival", "2", 1, {}};
		group->layout = "warframe";
		group->baseline = "dff604bd";
		group->capacity = 60;
		for (unsigned i = 0; i < 8; ++i)
			group->slots.push_back({"mod-" + std::to_string(i + 1), 7 - i, "mod", i ? "none" : "madurai", true, true});
		group->members.push_back({"A", "Balanced", "",
			{{"Intensify", "madurai", "mod-1", 5, 11, 7, "", "Rare", "", "", "Warframe", "+30% Ability Strength", 5},
				{"Stretch", "naramon", "mod-2", 5, 9, 6, "", "Uncommon", "", "", "Warframe", "+45% Ability Range", 5},
				{"Primed Continuity", "madurai", "mod-3", 5, 9, 5, "", "Legendary", "", "", "Warframe",
					"+30% Ability Duration", 10},
				{"Vitality", "vazarin", "mod-4", 10, 12, 4, "", "Common", "", "", "Warframe", "+100% Health", 10},
				{"Arcane Energize", "", "arcane-1", 5, {}, {}, "", "Legendary", "", "", "Warframe",
					"On Energy Pickup:\n60% chance to replenish 150 Energy to self and allies within 15m\n15s cooldown\n+1 Arcane Revive",
					5, true}}});
		group->members.front().shards = {"/ArchonCrystalUpgradeWeaponCritBoostFromHeat", "", "", "", ""};
		group->members.front().abilities = {"/DevourerConsumeAbility"};
		if (stats)
		{
			group->layout = "secondary";
			group->info.definition = "Vasto Prime";
			group->info.name = "Sidearms";
			group->members.front() = {"A", "Standard", "", {}};
			m.group.set(group);
			m.selected.set("A");
			service::BuildStats result;
			result.target = group->info.definition;
			result.profile = "Normal hitscan, body hits against neutral health";
			result.rules = "Example values";
			result.conditions = {{"weapon/galvanized-diffusion", 4, 2, true}};
			using Mode = service::BuildStats::Mode;
			for (auto mode : {Mode::selected, Mode::inactive, Mode::lower, Mode::upper})
			{
				double pellets = mode == Mode::selected ? 2.5 : mode == Mode::upper ? 3.1 : 1.9;
				result.states.push_back({mode,
					{{"critical_chance", .22}, {"critical_multiplier", 2.4}, {"multishot", pellets},
						{"expected_target_damage_per_trigger", 143.88 * pellets}},
					{{0, .78, 110, 110}, {1, .22, 264, 264}}});
			}
			result.excluded.emplace_back("Separate projectile health packets assumed");
			m.analysis.set(std::make_shared<BuildAnalysis const>(std::move(result), 0));
			m.page.set(MemberPage::statistics);
			return;
		}
		auto plan = std::make_shared<service::FormaPlan>();
		plan->status = service::FormaPlan::Status::optimal;
		plan->item = group->info.name;
		for (auto& slot : group->slots) plan->slots.emplace_back(slot.id, slot.polarity, slot.polarity);
		plan->builds.push_back({"A", 60, 36,
			{{"mod-1", "mod-1", "madurai", 6, "Intensify", 5}, {"mod-2", "mod-2", "none", 9, "Stretch", 5},
				{"mod-3", "mod-3", "none", 9, "Primed Continuity", 5}, {"mod-4", "mod-4", "none", 12, "Vitality", 10}},
			{{"Arcane Energize", 5}}, group->members.front().abilities, "Balanced"});
		m.group.set(group);
		m.selected.set("A");
		m.plan.set(plan);
		m.page.set(MemberPage::planned);
	}
} // namespace retinue::wfgui
