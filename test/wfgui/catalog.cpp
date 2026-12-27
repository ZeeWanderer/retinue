#include <doctest/doctest.h>
#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>
import retinue.wfgui.collection.catalog;

using namespace retinue;
using namespace retinue::wfgui;

TEST_CASE("Ranked inventory keeps variant identity, equipment evidence and listing filters independent")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->cursor = {1, 9};
	stock->upgrades = {1, 2};
	stock->observed = true;
	auto page = std::make_shared<service::UpgradeInventory>();
	page->cursor = stock->upgrades;
	page->items = {{"m#0", "m", "Serration", "base.png", 2, 0, 10, {}},
		{"m#10", "m", "Serration", "base.png", 1, 10, 10, {"Bow"}},
		{"m#?", "m", "Serration", "base.png", 1, {}, 10, {}}};
	data.upgrades.value = page;
	Filter f;
	f.category = 2;
	f.sort = Sort::rank;
	f.descending = true;
	auto rows = [&]
	{
		return project(Page::inventory, f, data, prefs).rows;
	};
	auto all = rows();
	REQUIRE(all->size() == 3);
	CHECK(all->front().id() == "m#10");
	CHECK(all->back().id() == "m#?");
	CHECK(all->at(0).key != all->at(1).key);
	f.options[unsigned(Facet::equipped)] = false;
	CHECK(rows()->empty());
	page->loadouts_observed = true;
	f.options[unsigned(Facet::equipped)] = true;
	f.options[unsigned(Facet::maxed)] = true;
	REQUIRE(rows()->size() == 1);
	auto prices = std::make_shared<service::Appraisals>();
	prices->arsenal = stock->cursor;
	prices->scope = service::AppraisalScope::upgrades;
	data.appraisals.value = prices;
	auto quote = std::make_shared<service::Appraisals::Row>();
	quote->slug = "serration";
	quote->subtype = "regular";
	quote->platinum = 12;
	data.estimates.emplace("m#10", quote);
	auto selected = rows()->front().target();
	CHECK(selected.id == "m");
	Navigation nav;
	REQUIRE(nav.prices(selected));
	auto demand = nav.interests();
	REQUIRE(demand.market);
	REQUIRE(demand.market->book);
	CHECK(demand.market->book->variant.rank == 10);
	CHECK(demand.market->book->variant.subtype == "regular");
	f.category = 3;
	CHECK(rows()->empty());
	f.category = 2;
	++stock->upgrades.revision;
	CHECK(rows()->empty());
}

TEST_CASE("Inventory and Mastery keep unit value, set quantity and missing-part cost distinct")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->cursor = {10, 20};
	stock->observed = stock->equipment_observed = true;
	auto prices = std::make_shared<service::Appraisals>();
	prices->arsenal = stock->cursor;
	prices->scope = service::AppraisalScope::stacks;
	data.appraisals.value = prices;
	for (auto id : {"A", "B", "C"})
	{
		stock->stacks.push_back({id, "Blueprint", "Components", {}, {}, 2});
		auto& gear = stock->items.emplace_back();
		gear.id = id;
		gear.name = id;
		gear.prime = true;
		gear.components.emplace_back();
		gear.rank_limit = 30;
		gear.mastery_per_rank = 100;
		gear.complete_sets = 42;
		auto quote = std::make_shared<service::Appraisals::Row>();
		quote->name = gear.name + " Prime Blueprint";
		quote->item = id;
		quote->slug = "item_" + gear.name;
		quote->vaulted = gear.id == "B";
		quote->mastered = gear.id == "A";
		quote->ducats = gear.id == "B" ? 100 : 15;
		if (gear.id != "C") quote->platinum = gear.id == "A" ? 4 : 10;
		quote->sets = gear.id == "B" ? 2 : 0;
		data.estimates[id] = quote;
	}
	Filter f;
	f.sort = Sort::ratio;
	f.descending = true;
	auto rows = project(Page::inventory, f, data, prefs).rows;
	REQUIRE(rows->size() == 3);
	CHECK(rows->front().target().slug == "item_B");
	CHECK(rows->back().id() == "C");
	f.descending = false;
	rows = project(Page::inventory, f, data, prefs).rows;
	CHECK(rows->front().name() == "A Prime Blueprint");
	CHECK(rows->back().id() == "C");
	f.options[unsigned(Facet::mastered)] = true;
	CHECK(project(Page::inventory, f, data, prefs).rows->size() == 1);
	f = {};
	f.category = 5;
	f.options[unsigned(Facet::complete)] = true;
	CHECK(project(Page::inventory, f, data, prefs).rows->empty());
	prices->scope = service::AppraisalScope::sets;
	rows = project(Page::inventory, f, data, prefs).rows;
	REQUIRE(rows->size() == 1);
	CHECK(rows->front().quantity == 2);
	f = {};
	f.method = Method::platinum;
	prices->scope = service::AppraisalScope::mastery;
	stock->items[0].rank = 28;
	rows = project(Page::mastery, f, data, prefs).rows;
	REQUIRE(rows->size() == 3);
	CHECK(rows->front().id() == "B");
	CHECK(rows->back().id() == "C");
	++stock->cursor.revision;
	CHECK(project(Page::mastery, f, data, prefs).rows->empty());
}

TEST_CASE("Sets sort by covered tradable slots, not surplus pieces or crafted progress")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->observed = true;
	auto prices = std::make_shared<service::Appraisals>();
	prices->scope = service::AppraisalScope::sets;
	data.appraisals.value = prices;
	for (auto name : {"A", "B", "C"})
	{
		auto& item = stock->items.emplace_back();
		item.name = item.id = name;
		item.prime = true;
		if (item.id == "C") continue;
		auto value = std::make_shared<service::Appraisals::Row>();
		value->item = name;
		value->sets = 0;
		value->components = {{"/a", "a", "Blade", "", 2, item.id == "B" ? 2u : 1u},
			{"/h", "h", "Handle", "", 1, item.id == "B" ? 1u : 99u}, {"/bp", "bp", "Blueprint", "", 1, 0}};
		data.estimates.emplace(name, value);
	}
	auto options = orderings(Page::inventory, 5);
	CHECK(std::ranges::contains(options, Sort::completion, &Ordering::sort));
	Filter f{.search = "blade", .category = 5, .sort = Sort::completion, .descending = true};
	auto rows = project(Page::inventory, f, data, prefs).rows;
	REQUIRE(rows->size() == 2);
	CHECK(rows->front().id() == "B");
	CHECK(rows->front().completion == doctest::Approx(2. / 3));
	CHECK(rows->back().completion == doctest::Approx(1. / 3));
	f.descending = false;
	CHECK(project(Page::inventory, f, data, prefs).rows->front().id() == "A");
}

TEST_CASE("Foundry vault choices only match Prime equipment with known vault status")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	auto add = [&](std::string name, bool prime, std::optional<bool> vaulted)
	{
		auto& item = stock->items.emplace_back();
		item.id = item.name = name;
		item.prime = prime;
		item.vaulted = vaulted;
	};
	add("Normal", false, false);
	add("Available Prime", true, false);
	add("Vaulted Prime", true, true);
	add("Unknown Prime", true, {});
	Filter f;
	for (bool vaulted : {false, true})
	{
		f.options[unsigned(Facet::vaulted)] = vaulted;
		auto rows = project(Page::foundry, f, data, prefs).rows;
		REQUIRE(rows->size() == 1);
		CHECK(rows->front().id() == (vaulted ? "Vaulted Prime" : "Available Prime"));
	}
	f.options[unsigned(Facet::vaulted)].reset();
	CHECK(project(Page::foundry, f, data, prefs).rows->size() == 4);
}

TEST_CASE("An absent inventory is not an empty inventory or a negative match")
{
	DesktopState data;
	Preferences prefs;
	auto source = std::make_shared<service::Arsenal>();
	data.arsenal.value = source;
	auto& item = source->items.emplace_back();
	item.id = "a";
	item.name = "A";
	item.rank_limit = 30;
	item.components.push_back({"b", "Part", "", "part", 2, 1, 0, 1});
	Filter f;
	f.options[unsigned(Facet::owned)] = false;
	CHECK(project(Page::foundry, f, data, prefs).rows->empty());
	source->equipment_observed = true;
	CHECK(project(Page::foundry, f, data, prefs).rows->size() == 1);
	f.options[unsigned(Facet::ready)] = false;
	CHECK(project(Page::foundry, f, data, prefs).rows->empty());
	source->observed = true;
	auto available = project(Page::foundry, f, data, prefs);
	REQUIRE(available.rows->size() == 1);
	CHECK(available.rows->front().quantity == 0);
	CHECK(available.rows->front().completion == .5);
	f.options[unsigned(Facet::favorite)] = true;
	prefs.toggle("b", {});
	CHECK(project(Page::foundry, f, data, prefs).rows->size() == 1);
	data.arsenal = {};
	source.reset();
	CHECK(available.rows->front().name() == "A");
}

TEST_CASE("A part lookup uses canonical identifiers even when the display name changes")
{
	DesktopState data;
	Preferences prefs;
	auto source = std::make_shared<service::RelicSelection>();
	data.relics.value = source;
	auto& row = source->items.emplace_back();
	row.name = "Vanguard A1";
	row.item = "v1";
	auto& part = row.rewards.emplace_back();
	part.item = "old";
	part.name = "Part";
	part.slug = "part";
	Filter f;
	f.search = "VanGUARD";
	auto matches = project(Page::relics, f, data, prefs, ItemTarget{"moved", "Renamed", "part"});
	REQUIRE(matches.rows->size() == 1);
	CHECK_FALSE(matches.rows->front().quantity.has_value());
	CHECK(matches.rows->front().highlighted_rewards == 1);
	CHECK(project(Page::relics, f, data, prefs).rows->front().highlighted_rewards == 0);
	f.search = "pArt";
	CHECK(project(Page::relics, f, data, prefs).rows->front().highlighted_rewards == 1);
	CHECK(project(Page::relics, f, data, prefs, ItemTarget{"other", "Part", "different"}).rows->empty());
}

TEST_CASE("Relic names sort by number within the same series")
{
	DesktopState data;
	Preferences prefs;
	auto source = std::make_shared<service::RelicSelection>();
	data.relics.value = source;
	for (auto name : {"Axi A10", "Axi A2", "Axi A1"})
	{
		auto& row = source->items.emplace_back();
		row.name = name;
		row.item = name;
	}
	Filter f;
	auto order = project(Page::relics, f, data, prefs);
	REQUIRE(order.rows->size() == 3);
	CHECK(order.rows->front().name() == "Axi A1");
	CHECK(order.rows->back().name() == "Axi A10");
	f.descending = true;
	CHECK(project(Page::relics, f, data, prefs).rows->front().name() == "Axi A10");

	source->items[1].platinum = 0;
	source->items[2].platinum = 5;
	f.sort = Sort::platinum;
	auto descending = project(Page::relics, f, data, prefs);
	CHECK(descending.rows->front().platinum == 5);
	CHECK_FALSE(descending.rows->back().platinum);
	f.descending = false;
	auto ascending = project(Page::relics, f, data, prefs);
	CHECK(ascending.rows->front().platinum == 0);
	CHECK_FALSE(ascending.rows->back().platinum);
}

TEST_CASE("Planner filters preserve unknown equipment and use visible grades for price and upgrades")
{
	DesktopState data;
	Preferences prefs;
	auto source = std::make_shared<service::RelicSelection>();
	data.relics.value = source;
	source->observed = true;
	source->items.resize(2);
	auto& a = source->items[0];
	auto& b = source->items[1];
	a.name = a.item = "A";
	b.name = b.item = "B";
	a.owned = 10;
	a.all_parts = true;
	a.all_equipment = false;
	a.missing_for_mastery = 0;
	b.owned = 1;
	a.refinements = {{"a", "Intact", 10, 2, 20, .03, .2}, {"ar", "Radiant", 0, 50, 70}};
	b.refinements = {{"b", "Flawless", 1, 6, 10, .05, -.1}};
	b.rewards.emplace_back().equipment = "weapon";
	Filter f;
	auto show = [&]
	{
		return project(Page::relics, f, data, prefs).rows;
	};
	f.sort = Sort::platinum;
	CHECK(show()->front().id() == "A");
	f.descending = true;
	CHECK(show()->front().id() == "A");
	f.options[unsigned(Facet::owned)] = true;
	CHECK(show()->front().id() == "B");
	f.tier = 4;
	CHECK(show()->empty());
	f.tier = 0;
	f.sort = Sort::platinum_gain;
	CHECK(show()->front().id() == "B");
	f.sort = Sort::ducat_gain;
	CHECK(show()->front().refinement_gain == .2);
	f.descending = false;
	CHECK(show()->front().refinement_gain == -.1);
	f.sort = Sort::missing;
	CHECK(show()->front().id() == "A");
	f.options[unsigned(Facet::equipment)] = false;
	REQUIRE(show()->size() == 1);
	CHECK(show()->front().id() == "A");
	f.options[unsigned(Facet::copies)] = false;
	CHECK(show()->empty());
	f.options = {};
	f.favorites_first = true;
	prefs.toggle("weapon", {});
	CHECK(show()->front().favorite_rewards == 1);
	f.options[unsigned(Facet::favorite)] = true;
	REQUIRE(show()->size() == 1);
	CHECK(show()->front().id() == "B");
	f.options[unsigned(Facet::parts)] = true;
	CHECK(show()->empty());
}

TEST_CASE("Relic cards group equivalent grades and do not invent a price across different drops")
{
	service::RelicSelection::Row row;
	row.refinements = {{"a", "Intact", 3, 7, 20}, {"b", "Intact", 2, 7, 20}, {"c", "Exceptional", 0, 8, 22},
		{"d", "Flawless", 1, 10, 28}, {"e", "Radiant", 1, 12, 32}, {"f", "Radiant", 2, 11, 32}};
	auto all = grades(row, false);
	REQUIRE(all.size() == 4);
	CHECK(all[0].name == "Intact");
	CHECK(all[0].owned == 5);
	CHECK(all[0].platinum == 7);
	CHECK(all[3].owned == 3);
	CHECK_FALSE(all[3].platinum);
	CHECK(all[3].ducats == 32);
	auto owned = grades(row, true);
	REQUIRE(owned.size() == 3);
	CHECK(owned[1].name == "Flawless");
}

TEST_CASE("Show in Foundry highlights every linked ingredient independently of search")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->observed = true;
	stock->stacks.push_back({"blade", "Blade", "Components", {}, {}, 1});
	auto& item = stock->items.emplace_back();
	item.id = "pair";
	item.name = "Dual swords";
	item.components = {
		{"blade", "Blade", {}, {}, 1, 1}, {"grip", "Grip", {}, {}, 1, 0}, {"blade", "Blade", {}, {}, 1, 1}};
	auto inventory = project(Page::inventory, {}, data, prefs).rows;
	REQUIRE(inventory->size() == 1);
	auto target = inventory->front().target();
	Filter f;
	auto linked = project(Page::foundry, f, data, prefs, target).rows;
	REQUIRE(linked->size() == 1);
	CHECK(linked->front().highlighted_parts == 0b101);
	CHECK(project(Page::foundry, f, data, prefs).rows->front().highlighted_parts == 0);
	f.search = "grip";
	auto combined = project(Page::foundry, f, data, prefs, target).rows;
	REQUIRE(combined->size() == 1);
	CHECK(combined->front().highlighted_parts == 0b111);
	CHECK(project(Page::foundry, f, data, prefs).rows->front().highlighted_parts == 0b010);
	f.search = "absent";
	CHECK(project(Page::foundry, f, data, prefs, target).rows->empty());
}

TEST_CASE("Material and recipe links work both ways and mastery needs no planner response")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->observed = stock->equipment_observed = true;
	auto& item = stock->items.emplace_back();
	item.id = "frame";
	item.name = "Example Prime";
	item.rank_limit = 30;
	item.prime = true;
	item.components.push_back({"built", "Chassis", {}, {}, 1, 0, 0, 0, {"bp"}, .75, true});
	item.relic_probability = .75;
	auto found = project(Page::foundry, {}, data, prefs, ItemTarget{"bp", "Other label", {}});
	REQUIRE(found.rows->size() == 1);
	CHECK(found.rows->front().highlighted_parts == 1);
	Filter f;
	f.method = Method::relics;
	auto missing = project(Page::mastery, f, data, prefs);
	REQUIRE(missing.rows->size() == 1);
	CHECK(missing.rows->front().probability == .75);
	auto source = std::make_shared<service::RelicSelection>();
	data.relics.value = source;
	source->observed = true;
	for (auto n : {0, 2})
	{
		auto& row = source->items.emplace_back();
		row.item = std::to_string(n);
		row.owned = n;
		row.rewards.emplace_back().item = "bp";
	}
	f.options[unsigned(Facet::owned)] = true;
	auto owned = project(Page::relics, f, data, prefs, ItemTarget{"built", "Chassis", {}, {"bp"}});
	REQUIRE(owned.rows->size() == 1);
	CHECK(owned.rows->front().quantity == 2);
}

TEST_CASE("Mastery counts Archweapons separately and projects all favorite ranks independent of filters")
{
	DesktopState data;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->equipment_observed = stock->observed = true;
	for (auto category : {"Archwing", "Arch-Gun", "Arch-Melee", "Sentinels"})
	{
		auto& gear = stock->items.emplace_back();
		gear.id = gear.category = gear.name = category;
		gear.rank_limit = 30;
		gear.rank = gear.id == "Archwing" ? 30 : 10;
		gear.mastery_per_rank = gear.id == "Archwing" || gear.id == "Sentinels" ? 200 : 100;
	}
	Preferences prefs;
	prefs.toggle("Archwing", {});
	prefs.toggle("Arch-Gun", {});
	Filter filter;
	filter.search = "No matches";
	auto page = project(Page::mastery, filter, data, prefs);
	CHECK(page.rows->empty());
	CHECK(page.progress.groups[0].total == 1);
	CHECK(page.progress.groups[0].mastered == 1);
	CHECK(page.progress.groups[1].total == 2);
	CHECK(page.progress.groups[2].total == 1);
	CHECK(page.progress.favored == 2000);
	prefs.toggle("Sentinels", {});
	CHECK(project(Page::mastery, {}, data, prefs).progress.favored == 6000);
	stock->equipment_observed = false;
	CHECK(project(Page::mastery, {}, data, prefs).progress.favored == 0);
}

TEST_CASE("Show in Relic Planner keeps the selected family and highlights only matching rewards")
{
	DesktopState data;
	Preferences prefs;
	auto source = std::make_shared<service::RelicSelection>();
	data.relics.value = source;
	source->observed = true;
	source->items.resize(3);
	auto& lith = source->items[0];
	lith.item = "a1";
	lith.name = "Lith A1 Relic";
	lith.owned = 3;
	lith.refinements = {{"a1", "Intact", 2, {}, {}}, {"a1r", "Radiant", 1, {}, {}}};
	lith.rewards.emplace_back().item = "other";
	auto& reward = lith.rewards.emplace_back();
	reward.item = "part";
	reward.name = "Prime Barrel";
	auto& meso = source->items[1];
	meso.item = "b2";
	meso.name = "Meso B2 Relic";
	meso.rewards.push_back(reward);
	source->items[2].item = "a10";
	source->items[2].name = "Lith A10 Relic";

	auto follow = [&](ItemTarget target)
	{
		Navigation nav;
		REQUIRE(nav.relics(Family::all, target));
		return project(nav.page(), {}, data, prefs, nav.reward()).rows;
	};
	auto all = project(Page::relics, {}, data, prefs).rows;
	REQUIRE(all->size() == 3);
	REQUIRE(all->front().id() == "a1");
	auto family = follow(all->front().target());
	REQUIRE(family->size() == 1);
	CHECK(family->front().id() == "a1");
	CHECK(family->front().quantity == 3);
	CHECK(family->front().highlighted_rewards == 0);
	auto visible = grades(*family->front().relic, false);
	REQUIRE(visible.size() == 2);
	CHECK(visible[0].name == "Intact");
	CHECK(visible[0].owned == 2);
	CHECK(visible[1].name == "Radiant");
	CHECK(visible[1].owned == 1);
	auto refined = follow({"a1r", "Lith A1 (Radiant)", {}});
	REQUIRE(refined->size() == 1);
	CHECK(refined->front().id() == "a1");

	auto drops = follow({reward.item, reward.name, reward.slug});
	REQUIRE(drops->size() == 2);
	CHECK(drops->front().id() == "a1");
	CHECK(drops->front().highlighted_rewards == 2);
	CHECK(drops->back().id() == "b2");
	CHECK(drops->back().highlighted_rewards == 1);
}

TEST_CASE("Favorites keep Foundry priority without overriding Inventory prices or Mastery recommendations")
{
	Preferences prefs;
	prefs.toggle("unknown", {});
	prefs.toggle("Alpha", {});
	DesktopState data;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->observed = stock->equipment_observed = true;
	auto prices = std::make_shared<service::Appraisals>();
	data.appraisals.value = prices;
	prices->scope = service::AppraisalScope::stacks;
	auto quote = [&](std::string const& id, unsigned platinum)
	{
		auto value = std::make_shared<service::Appraisals::Row>();
		value->item = id;
		value->platinum = platinum;
		data.estimates[id] = value;
	};
	for (auto id : {"unknown", "cheap", "expensive"}) stock->stacks.push_back({id, id, "Components", {}, {}, 1});
	quote("cheap", 4);
	quote("expensive", 10);
	Filter f;
	f.sort = Sort::platinum;
	for (bool descending : {false, true})
	{
		f.descending = descending;
		auto rows = project(Page::inventory, f, data, prefs).rows;
		REQUIRE(rows->size() == 3);
		CHECK(rows->front().id() == (descending ? "expensive" : "cheap"));
		CHECK(rows->at(1).id() == (descending ? "cheap" : "expensive"));
		CHECK(rows->back().id() == "unknown");
		CHECK_FALSE(rows->back().platinum);
		CHECK(rows->back().favorite);
	}

	prices->scope = service::AppraisalScope::mastery;
	data.estimates.clear();
	for (auto id : {"Alpha", "Beta"})
	{
		auto& gear = stock->items.emplace_back();
		gear.name = gear.id = id;
		gear.rank_limit = 30;
		gear.mastery_per_rank = 100;
		gear.rank = gear.id == "Alpha" ? 29 : 0;
	}
	quote("Alpha", 4);
	quote("Beta", 10);
	f = {};
	f.method = Method::platinum;
	auto mastery = project(Page::mastery, f, data, prefs);
	REQUIRE(mastery.rows->size() == 2);
	CHECK(mastery.rows->front().id() == "Beta");
	CHECK(mastery.rows->front().ratio == 300);
	CHECK(mastery.rows->back().id() == "Alpha");
	CHECK(mastery.rows->back().ratio == 25);
	CHECK(mastery.rows->back().favorite);
	CHECK(mastery.progress.favored == 100);
	f = {};
	f.descending = true;
	auto foundry = project(Page::foundry, f, data, prefs);
	REQUIRE(foundry.rows->size() == 2);
	CHECK(foundry.rows->front().id() == "Alpha");
	CHECK(prefs.favorite("unknown"));
	CHECK(prefs.favorite("Alpha"));
}

TEST_CASE("Foundry Ready and Mastery Easy require both weapon copies for an unowned pair")
{
	DesktopState data;
	Preferences prefs;
	auto stock = std::make_shared<service::Arsenal>();
	data.arsenal.value = stock;
	stock->observed = stock->equipment_observed = true;
	auto& gear = stock->items.emplace_back();
	gear.id = "pair";
	gear.name = "Dual Pistols";
	gear.category = "Secondary";
	gear.rank_limit = 30;
	gear.components.push_back({"pistol", "Pistol", {}, {}, 2, 2, 0, 2});
	gear.complete_sets = 1;
	Filter ready, easy;
	ready.options[unsigned(Facet::ready)] = true;
	easy.method = Method::easy;
	auto foundry = project(Page::foundry, ready, data, prefs).rows;
	auto mastery = project(Page::mastery, easy, data, prefs).rows;
	REQUIRE(foundry->size() == 1);
	REQUIRE(mastery->size() == 1);
	CHECK(foundry->front().id() == "pair");
	CHECK(foundry->front().quantity == 0);
	CHECK(foundry->front().completion == 1);
	CHECK(mastery->front().id() == "pair");
	CHECK(mastery->front().completion == 1);

	auto& pistols = gear.components.front();
	pistols.owned = pistols.allocated = 1;
	gear.complete_sets = 0;
	CHECK(project(Page::foundry, ready, data, prefs).rows->empty());
	CHECK(project(Page::mastery, easy, data, prefs).rows->empty());
}
