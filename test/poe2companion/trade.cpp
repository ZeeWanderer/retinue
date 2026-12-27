#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <vector>
#include <chrono>
#include <string>
#include <utility>
#include <variant>
#include <doctest/doctest.h>
import retinue.poe2.companion.trade;

namespace
{
	using namespace retinue::poe2::companion;
	using namespace std::chrono_literals;

	TEST_CASE("Market appends all listing stats as a new group or none, and cancels stale lookups")
	{
		Trade t;
		t.draft.groups.push_back({"and", {{"explicit.keep", {}, {}}}, {}});
		t.results.emplace().listings.emplace_back().stat_ids = {"explicit.life", "implicit.attribute"};
		auto request = [&]
		{
			t.add_listing_stats(0);
			auto& pending = t.interest(Interest::listing_stats);
			REQUIRE(pending.request);
			CHECK(std::get<trade::Catalog>(*pending.request).ids == t.results->listings.front().stat_ids);
			trade::Reply reply;
			reply.revision = pending.revision;
			reply.choices.push_back({"explicit.life", "Life", "explicit", {}, true, {}});
			return reply;
		};
		auto now = Clock::now();
		t.deliver(Interest::listing_stats, request(), now);
		CHECK_FALSE(t.message.empty());
		CHECK(t.results.has_value());
		CHECK(t.draft.groups.size() == 1);
		auto all = request();
		all.choices.push_back({"implicit.attribute", "Attribute", "implicit", {}, false, {{"n:7", "Strength"}}});
		t.search(now);
		t.deliver(Interest::listing_stats, all, now);
		CHECK(t.draft.groups.size() == 1);
		trade::Reply failure;
		failure.revision = t.interest(Interest::search).revision;
		failure.status = "unavailable";
		t.deliver(Interest::search, std::move(failure), now);
		all.revision = request().revision;
		t.deliver(Interest::listing_stats, std::move(all), now);
		REQUIRE(t.draft.groups.size() == 2);
		CHECK(t.active_group == 1);
		REQUIRE(t.draft.groups.back().filters.size() == 2);
		CHECK(t.draft.groups.back().filters[1].option == "n:7");
		CHECK_FALSE(t.results);
	}

	TEST_CASE("revealing exact mod types never substitutes a filter the user already selected")
	{
		Trade t;
		auto& row = t.item.emplace().modifiers.emplace_back();
		row.id = "desecrated.stat_6";
		row.explicit_id = "explicit.stat_6";
		row.resolution = "resolved";
		row.all_mods.min = 21;
		t.select(0);
		REQUIRE(t.filter(row.explicit_id));
		t.filter(row.explicit_id)->bounds.min = 24;
		t.mod_display = ModDisplay::exact;
		CHECK(t.filter_id(row) == row.explicit_id);
		t.select(0);
		CHECK(t.filter_id(row) == row.id);
		t.select(0);
		t.mod_display = ModDisplay::compact;
		CHECK(t.filter_id(row) == row.id);
		REQUIRE(t.filter(row.id));
		CHECK(t.filter(row.id)->bounds.min == 24.);
		t.select(0);
		t.select(0);
		CHECK_FALSE(t.filter(row.id));
		REQUIRE(t.filter(row.explicit_id));
		CHECK_FALSE(t.filter(row.explicit_id)->disabled);
		CHECK(t.filter(row.explicit_id)->bounds.min == 24.);
	}

	TEST_CASE("Evaluate disclosure only offers the next meaningful change to the displayed modifiers")
	{
		trade::Modifier hidden, alias, crafted;
		hidden.merged_into = {"property.ev"};
		alias.section = "desecrated";
		alias.explicit_id = "explicit.stat_6";
		alias.merged_into = {"pseudo.total"};
		crafted.section = "crafted";
		crafted.explicit_id = "explicit.stat_7";
		ModDisclosure compact{ModDisplay::compact};
		CHECK_FALSE(compact.include(hidden, false));
		CHECK(compact.include(alias, false));
		CHECK(compact.hidden == 1);
		CHECK(compact.next() == ModDisplay::expanded);
		CHECK(compact.label() == "Show 1 Hidden Mod");
		ModDisclosure expanded{ModDisplay::expanded};
		trade::Modifier slot;
		slot.resolution = "unrevealed";
		CHECK(expanded.include(slot, false));
		slot.merged_into = {"pseudo.pseudo_number_of_unrevealed_prefix_mods"};
		CHECK_FALSE(expanded.include(slot, false));
		CHECK(expanded.hidden == 0);
		CHECK(expanded.include(hidden, false));
		CHECK(expanded.next() == ModDisplay::compact);
		CHECK(expanded.include(alias, false));
		CHECK(expanded.next() == ModDisplay::exact);
		CHECK(expanded.label() == "Show Desecrated Mods");
		CHECK(expanded.include(crafted, false));
		CHECK(expanded.label() == "Show Exact Mod Types");
		ModDisclosure exact{ModDisplay::exact};
		CHECK(exact.include(alias, false));
		CHECK(exact.next() == ModDisplay::compact);
		CHECK(exact.label() == "Show as Explicit");
		CHECK(exact.include(hidden, false));
		CHECK(exact.label() == "Hide Extra Mods");
		ModDisclosure active{ModDisplay::compact};
		CHECK(active.include(alias, true));
		CHECK(active.include(hidden, true));
		CHECK_FALSE(active.next());
	}

	TEST_CASE("a full Exchange draft restores the labels on both sides from one lookup")
	{
		Trade t;
		trade::Draft draft;
		for (unsigned i = 0; i < 32; ++i)
		{
			draft.have.push_back("have" + std::to_string(i));
			draft.want.push_back("want" + std::to_string(i));
		}
		t.reset(std::move(draft));
		auto& request = t.interest(Interest::metadata);
		REQUIRE(request.request);
		auto& ids = std::get<trade::Catalog>(*request.request).ids;
		REQUIRE(ids.size() == 64);
		trade::Reply result;
		result.revision = request.revision;
		for (auto& id : ids) result.choices.push_back({id, "Label " + id, "Currency", {}, false, {}});
		t.deliver(Interest::metadata, std::move(result), Clock::now());
		REQUIRE(t.options.size() == 64);
		CHECK(t.options.front().label == "Label have0");
		CHECK(t.options.back().label == "Label want31");
	}

	TEST_CASE("paging follows the visible tail, coalesces requests and stops on a failed fetch")
	{
		Trade t;
		t.expanded = true;
		auto& table = t.results.emplace();
		table.handle = 23;
		table.search_id = "a";
		table.next = 10;
		table.listings.resize(10);
		table.listings.front().id = "same";
		auto now = Clock::now();
		CHECK_FALSE(t.visible_rows(7.49, false, false));
		REQUIRE(t.visible_rows(7.5, false, false));
		CHECK_FALSE(t.visible_rows(9, true, false));
		auto& request = t.interest(Interest::page);
		REQUIRE(request.request);
		CHECK(std::get<trade::Page>(*request.request).offset == 10);
		trade::Reply page;
		page.handle = 23;
		page.search_id = "a";
		page.revision = request.revision;
		page.listings.emplace_back().id = "same";
		page.listings.emplace_back().id = "new";
		page.next = 20;
		t.deliver(Interest::page, std::move(page), now);
		CHECK(table.listings.size() == 11);
		CHECK(table.listings.back().id == "new");
		CHECK_FALSE(t.visible_rows(8, false, false));
		table.listings.resize(20);
		CHECK_FALSE(t.visible_rows(18, false, false));
		REQUIRE(t.visible_rows(18, true, false));
		trade::Reply error;
		error.revision = request.revision;
		error.status = "rate_limited";
		error.retry_ms = 1500;
		error.budget_observed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		t.deliver(Interest::page, std::move(error), now);
		CHECK(t.message.empty());
		CHECK(t.result_error == "rate_limited");
		CHECK_FALSE(t.visible_rows(20, true, true));
		CHECK(table.listings.size() == 20);
		t.search(now + 2s, true);
		CHECK(t.result_error.empty());
		CHECK(t.fetching());
		CHECK(table.listings.size() == 20);
	}

	TEST_CASE("sort retains listings until the replacement's first page and rejects prior revisions")
	{
		Trade t;
		auto now = Clock::now();
		t.search(now);
		trade::Reply original;
		original.revision = t.interest(Interest::search).revision;
		original.listings.emplace_back().id = "first";
		t.deliver(Interest::search, std::move(original), now);
		REQUIRE(t.results);
		t.sort("ilvl", now);
		CHECK(t.results->stale);
		auto old = t.interest(Interest::search).revision;
		t.sort("price", now);
		trade::Reply stale;
		stale.revision = old;
		t.deliver(Interest::search, std::move(stale), now);
		REQUIRE(t.fetching());
		trade::Reply next;
		next.revision = t.interest(Interest::search).revision;
		next.handle = 12;
		next.next = 0;
		next.search_id = "next";
		t.deliver(Interest::search, std::move(next), now);
		REQUIRE(t.busy(Interest::page));
		REQUIRE(t.results->listings.size() == 1);
		CHECK(t.results->listings[0].id == "first");
		trade::Reply page;
		page.revision = t.interest(Interest::page).revision;
		page.handle = 12;
		page.search_id = "next";
		page.listings.emplace_back().id = "new";
		t.deliver(Interest::page, std::move(page), now);
		REQUIRE(t.results->listings.size() == 1);
		CHECK(t.results->listings[0].id == "new");
		CHECK_FALSE(t.results->stale);
	}

	TEST_CASE("mixed listing prices are an optional projection over the seller's original ask")
	{
		Trade t;
		auto now = Clock::now();
		auto publish = [&]
		{
			t.search(now);
			trade::Reply table;
			table.revision = t.interest(Interest::search).revision;
			table.league = "Published league";
			table.handle = 9;
			table.next = 3;
			table.search_id = "published";
			for (auto currency : {"divine", "exalted", "exalted"})
			{
				auto& row = table.listings.emplace_back();
				row.amount = table.listings.size() == 1 ? 1 : table.listings.size() == 2 ? 75 : 100;
				row.currency = currency;
			}
			t.deliver(Interest::search, std::move(table), now);
		};
		auto order = [&](std::vector<unsigned> expected)
		{
			CHECK(*t.listing_order() == expected);
		};
		auto quote = [&]
		{
			trade::Reply reply;
			reply.revision = t.interest(Interest::rates).revision;
			reply.league = "Published league";
			reply.rates = {{"divine", 100}, {"exalted", 1}};
			return reply;
		};
		SUBCASE("exchange lots are different products")
		{
			t.exchange = true;
			publish();
			CHECK_FALSE(t.busy(Interest::rates));
		}
		SUBCASE("descending ties still use fetch order")
		{
			t.draft.descending = true;
			publish();
			t.deliver(Interest::rates, quote(), now);
			order({0, 2, 1});
		}
		SUBCASE("provider sort keeps comparisons but never reorders rows")
		{
			t.draft.sort = "indexed";
			publish();
			t.deliver(Interest::rates, quote(), now);
			order({0, 1, 2});
			REQUIRE(t.equivalent(0));
			CHECK(t.equivalent(0)->amount == 100);
		}
		auto accepted = [&]
		{
			publish();
			REQUIRE(t.busy(Interest::rates));
			CHECK_FALSE(t.fetching());
			auto& request = std::get<trade::Prices>(*t.interest(Interest::rates).request);
			CHECK(request.rates);
			CHECK(request.league == "Published league");
			CHECK(request.quote == "exalted");
			CHECK(request.instruments.size() == 2);
			order({0, 1, 2});
		};
		SUBCASE("a failed, stale or unrelated conversion is not a failed search")
		{
			accepted();
			auto reply = quote();
			SUBCASE("missing currency")
			{
				reply.rates.pop_back();
			}
			SUBCASE("bad factor")
			{
				reply.rates.front().factor = -1;
			}
			SUBCASE("source league")
			{
				reply.league = "Other";
			}
			SUBCASE("expired")
			{
				reply.stale = true;
			}
			SUBCASE("unavailable")
			{
				reply.status = "unavailable";
			}
			t.deliver(Interest::rates, std::move(reply), now);
			CHECK_FALSE(t.equivalent(0));
			CHECK(t.message.empty());
			CHECK(t.expanded);
			order({0, 1, 2});
		}
		SUBCASE("a replacement owns its own quote and an old answer cannot consume it")
		{
			accepted();
			auto old = quote();
			publish();
			t.deliver(Interest::rates, std::move(old), now);
			CHECK(t.busy(Interest::rates));
			order({0, 1, 2});
			t.changed();
			CHECK_FALSE(t.busy(Interest::rates));
			CHECK_FALSE(t.equivalent(0));
		}
		SUBCASE("appending pages reuses the base conversion and reselects the most common quote")
		{
			accepted();
			auto publication = t.publication;
			t.deliver(Interest::rates, quote(), now);
			order({1, 0, 2});
			CHECK(t.publication == publication);
			CHECK(t.results->listings[0].currency == "divine");
			CHECK(t.results->listings[0].amount == 1);
			REQUIRE(t.equivalent(0));
			CHECK(t.equivalent(0)->currency == "exalted");
			CHECK_FALSE(t.equivalent(1));
			auto append = [&](std::string id)
			{
				REQUIRE(t.visible_rows(20, true, false));
				trade::Reply page;
				page.revision = t.interest(Interest::page).revision;
				page.handle = 9;
				page.search_id = "published";
				page.next = t.results->listings.size() + 1;
				auto& row = page.listings.emplace_back();
				row.currency = id;
				row.amount = 2;
				t.deliver(Interest::page, std::move(page), now);
			};
			append("divine");
			CHECK_FALSE(t.busy(Interest::rates));
			order({1, 0, 2, 3});
			REQUIRE(t.equivalent(1));
			CHECK(t.equivalent(1)->currency == "divine");
			CHECK(t.equivalent(1)->amount == .75);
			append("chaos");
			REQUIRE(t.busy(Interest::rates));
			order({0, 1, 2, 3, 4});
			t.deliver(Interest::rates, quote(), now);
			order({0, 1, 2, 3, 4});
			CHECK_FALSE(t.equivalent(4));
			CHECK(t.equivalent(1));
		}
	}

	TEST_CASE("failed searches keep retry available and never manufacture an empty table")
	{
		Trade t;
		auto now = Clock::now();
		auto fail = [&](Interest interest)
		{
			trade::Reply error;
			error.revision = t.interest(interest).revision;
			error.status = "invalid_response";
			t.deliver(interest, std::move(error), now);
			CHECK_FALSE(t.fetching());
			if (t.results)
			{
				CHECK(t.result_error == "invalid_response");
				CHECK(t.message.empty());
			}
			else CHECK(t.message == "invalid_response");
		};
		t.search(now);
		fail(Interest::search);
		CHECK_FALSE(t.expanded);
		t.search(now);
		trade::Reply next;
		next.revision = t.interest(Interest::search).revision;
		next.handle = 21;
		next.next = 0;
		t.deliver(Interest::search, std::move(next), now);
		REQUIRE(t.busy(Interest::page));
		fail(Interest::page);
		CHECK_FALSE(t.expanded);
		CHECK_FALSE(t.results);
		t.results.emplace().total = 42;
		t.sort("price", now);
		fail(Interest::search);
		CHECK(t.expanded);
		REQUIRE(t.results);
		CHECK(t.results->total == 42);
	}

	TEST_CASE("unidentified uniques wait for an explicit name and retain it through delayed details")
	{
		Trade t;
		auto now = Clock::now();
		t.inspect("copied ring", true, {});
		trade::Reply reply;
		reply.league = "Standard";
		auto& item = reply.item.emplace();
		item.rarity = "Unique";
		item.base = "Gold Ring";
		item.variants = {"Andvarius", "Perandus Seal", "Ventor's Gamble"};
		item.level = 82;
		item.conditions = {"Unidentified", "Not Cultivated Vaal Unique", "Modifiable"};
		item.ranking = "loading";
		reply.revision = t.interest(Interest::item).revision;
		t.deliver(Interest::item, reply, now);
		REQUIRE(t.choosing_variant());
		CHECK_FALSE(t.choose_variant(3, now));
		t.search(now);
		CHECK_FALSE(t.busy(Interest::search));
		CHECK_FALSE(t.busy(Interest::estimate));
		REQUIRE(t.choose_variant(1, now));
		CHECK_FALSE(t.choose_variant(0, now));
		REQUIRE(t.busy(Interest::search));
		auto revision = t.interest(Interest::search).revision;
		auto& request = std::get<trade::Search>(*t.interest(Interest::search).request);
		CHECK(request.automatic);
		CHECK(request.draft.name == "Perandus Seal");
		CHECK(request.draft.conditions == item.conditions);
		CHECK(request.draft.level.min == 82);
		REQUIRE(t.busy(Interest::detail));
		item.ranking = "ready";
		reply.revision = t.interest(Interest::detail).revision;
		t.deliver(Interest::detail, std::move(reply), now);
		CHECK(t.item_name() == "Perandus Seal");
		CHECK_FALSE(t.choosing_variant());
		CHECK(t.interest(Interest::search).revision == revision);
		t.option_row = 1;
		t.pick(Picker::condition);
		REQUIRE(t.catalog);
		REQUIRE(t.catalog->choices.size() == 2);
		CHECK_FALSE(t.busy(Interest::catalog));
		t.choose(1);
		CHECK_FALSE(t.fetching());
		CHECK(std::ranges::contains(t.draft.conditions, "Cultivated Vaal Unique"));
		CHECK_FALSE(std::ranges::contains(t.draft.conditions, "Not Cultivated Vaal Unique"));
		CHECK(std::ranges::contains(t.draft.conditions, "Unidentified"));
		t.inspect("different item", true, {});
		CHECK(t.item_name().empty());
		CHECK_FALSE(t.choose_variant(1, now));
	}

	TEST_CASE("automatic gem search keeps exact sockets when Broad relaxes level")
	{
		Trade t;
		t.inspect("Tame Beast", true, {});
		trade::Reply reply;
		reply.league = "Standard";
		reply.revision = t.interest(Interest::item).revision;
		auto& item = reply.item.emplace();
		item.base = "Tame Beast";
		item.rarity = "Gem";
		item.category = "gem.activegem";
		item.base_required = item.automatic = true;
		auto& level = item.modifiers.emplace_back();
		level.id = "property.gem_level";
		level.resolution = "resolved";
		level.selected = true;
		level.all_mods.min = 13;
		level.fuzzy.min = 11;
		auto& sockets = item.modifiers.emplace_back();
		sockets.id = "property.gem_sockets";
		sockets.resolution = "resolved";
		sockets.selected = true;
		sockets.fuzzy = sockets.all_mods = {2, 2};
		t.deliver(Interest::item, std::move(reply), Clock::now());
		REQUIRE(t.busy(Interest::search));
		CHECK_FALSE(t.busy(Interest::estimate));
		auto& request = std::get<trade::Search>(*t.interest(Interest::search).request);
		CHECK(request.automatic);
		CHECK_FALSE(request.draft.omit_base);
		REQUIRE(t.filter("property.gem_level"));
		CHECK(t.filter("property.gem_level")->bounds.min == 13);
		CHECK_FALSE(t.filter("property.gem_level")->bounds.max);
		t.preset(Profile::broad);
		REQUIRE(t.filter("property.gem_level"));
		CHECK(t.filter("property.gem_level")->bounds.min == 11);
		REQUIRE(t.filter("property.gem_sockets"));
		CHECK(t.filter("property.gem_sockets")->bounds.min == 2);
		CHECK(t.filter("property.gem_sockets")->bounds.max == 2);
	}

	TEST_CASE("equipment estimates and listings have independent lifetimes")
	{
		auto now = Clock::now();
		for (auto rarity : {"Normal", "Magic", "Rare", "Unique"})
		{
			Trade t;
			t.inspect("item", true, {});
			trade::Reply inspected;
			inspected.league = "Standard";
			inspected.revision = t.interest(Interest::item).revision;
			auto& item = inspected.item.emplace();
			item.rarity = rarity;
			item.category = "armour.chest";
			item.automatic = true;
			item.prediction_available = true;
			t.deliver(Interest::item, std::move(inspected), now);
			REQUIRE(t.busy(Interest::estimate));
			REQUIRE(t.busy(Interest::search));
			trade::Reply listings;
			listings.revision = t.interest(Interest::search).revision;
			listings.listings.emplace_back();
			t.deliver(Interest::search, std::move(listings), now);
			trade::Reply price;
			price.revision = t.interest(Interest::estimate).revision;
			price.prices.emplace_back().value = 25;
			t.deliver(Interest::estimate, std::move(price), now);
			CHECK(t.results);
			REQUIRE(t.estimates.size() == 1);
			t.changed();
			REQUIRE(t.estimates.size() == 1);
			t.close();
			CHECK(t.estimates.empty());
		}
	}

	TEST_CASE("a rejected estimate never flashes or carries over to the next item")
	{
		Trade t;
		auto open = [&](bool eligible)
		{
			t.inspect("item", true, {});
			trade::Reply reply;
			reply.revision = t.interest(Interest::item).revision;
			auto& item = reply.item.emplace();
			item.rarity = "Rare";
			item.prediction_available = eligible;
			t.deliver(Interest::item, std::move(reply), Clock::now());
		};
		open(true);
		trade::Reply late;
		late.revision = t.interest(Interest::estimate).revision;
		late.prices.emplace_back().value = 25;
		open(false);
		CHECK_FALSE(t.busy(Interest::estimate));
		t.deliver(Interest::estimate, std::move(late), Clock::now());
		CHECK(t.estimates.empty());
	}

	TEST_CASE("estimate details load once and suggestions only enable editable rows")
	{
		Trade t;
		t.item.emplace();
		for (auto id : {"existing", "extra", "unsupported", "negative"})
		{
			auto& row = t.item->modifiers.emplace_back();
			row.id = id;
			row.resolution = row.id == "unsupported" ? "unknown" : "resolved";
			row.all_mods.min = 17;
		}
		t.select(0);
		t.estimates.emplace_back().value = 8;
		CHECK_FALSE(t.busy(Interest::factors));
		t.toggle_estimate();
		auto& details = t.interest(Interest::factors);
		REQUIRE(details.request);
		CHECK(std::get<trade::Estimate>(*details.request).details);
		trade::Reply reply;
		reply.revision = details.revision;
		t.toggle_estimate();
		CHECK_FALSE(t.expanded_estimate);
		auto& price = reply.prices.emplace_back();
		price.value = 9;
		price.suggested = {"existing", "extra", "unsupported"};
		price.lowering = {"negative"};
		t.deliver(Interest::factors, std::move(reply), Clock::now());
		CHECK(t.estimates.front().value == 8);
		t.toggle_estimate();
		CHECK_FALSE(t.busy(Interest::factors));
		t.apply_suggestions();
		t.apply_suggestions();
		REQUIRE(t.filter("existing"));
		CHECK_FALSE(t.filter("existing")->disabled);
		REQUIRE(t.filter("extra"));
		CHECK(t.filter("extra")->bounds.min == 17);
		CHECK_FALSE(t.filter("extra")->disabled);
		CHECK_FALSE(t.filter("unsupported"));
		CHECK_FALSE(t.filter("negative"));
	}

	TEST_CASE("Evaluate offers Exact independently from the default and keeps a selected recipe visible")
	{
		Settings settings;
		settings.profiles.defaults[0] = {Profile::custom, 1};
		settings.profiles.rules.push_back({{Profile::custom, 1}, "Missing recipe", {true}, 0, 50, false, {}});
		Trade t;
		t.inspect("Sorrow Shroud", true, settings);
		trade::Reply result;
		result.revision = t.interest(Interest::item).revision;
		auto& item = result.item.emplace();
		item.profile = "nonunique";
		item.offer_exact = true;
		auto& mod = item.modifiers.emplace_back();
		mod.id = "explicit.life";
		mod.resolution = "resolved";
		mod.exact = true;
		t.deliver(Interest::item, std::move(result), Clock::now());
		auto* exact = t.profiles().find({Profile::exact});
		REQUIRE(exact);
		CHECK_FALSE(exact->applies[0]);
		CHECK(t.available(*exact));
		CHECK(t.profile == ProfileId{Profile::quick});
		CHECK_FALSE(t.filter("explicit.life"));
		t.item->offer_exact = false;
		CHECK_FALSE(t.available(*exact));
		t.item->offer_exact = true;
		t.preset(Profile::exact);
		CHECK(t.filter("explicit.life"));
		t.item->offer_exact = false;
		CHECK(t.available(*exact));
		t.preset(Profile::quick);
		CHECK_FALSE(t.available(*exact));
	}

	TEST_CASE("Broad relaxes just the weakest distinct active filter on an explicit change")
	{
		Settings settings;
		settings.profiles.defaults[0] = {Profile::broad};
		Trade t;
		t.inspect("Ring", true, settings);
		trade::Reply result;
		result.revision = t.interest(Interest::item).revision;
		auto& item = result.item.emplace();
		item.profile = "nonunique";
		item.offer_exact = true;
		auto add = [&](char const* id, unsigned rank)
		{
			auto& row = item.modifiers.emplace_back();
			row.id = id;
			row.resolution = "resolved";
			row.selected = row.exact = true;
			row.broad_rank = rank;
			row.fuzzy.min = 90;
			row.all_mods.min = 100;
		};
		add("weak", 4);
		add("desecrated.life", 3);
		item.modifiers.back().explicit_id = "explicit.life";
		add("manual", 0);
		add("strong", 1);
		add("middle", 2);
		add("strong", 1);
		t.deliver(Interest::item, std::move(result), Clock::now());
		REQUIRE(t.profile == ProfileId{Profile::broad});
		REQUIRE(t.filter("weak"));
		CHECK_FALSE(t.filter("weak")->disabled);
		CHECK(t.filter("weak")->bounds.min == 90);
		t.preset(Profile::exact);
		t.select(0);
		t.select(1);
		t.preset(Profile::broad);
		t.preset(Profile::broad);
		REQUIRE(t.filter("desecrated.life"));
		CHECK(t.filter("desecrated.life")->disabled);
		CHECK(t.filter("desecrated.life")->bounds.min == 90);
		CHECK_FALSE(t.filter("explicit.life"));
		CHECK(t.filter("weak")->disabled);
		CHECK_FALSE(t.filter("manual")->disabled);
		CHECK(t.filter("middle")->disabled);
		CHECK_FALSE(t.filter("strong")->disabled);
		t.preset(Profile::quick);
		t.select(0);
		t.select(1);
		t.select(4);
		t.preset(Profile::broad);
		CHECK_FALSE(t.filter("strong")->disabled);
		CHECK_FALSE(t.filter("manual")->disabled);
	}

	TEST_CASE("Broad changes ranges but retains manual selections; Quick restores the ranked defaults")
	{
		Trade t;
		t.item.emplace();
		for (auto id : {"one", "two"})
		{
			auto& stat = t.item->modifiers.emplace_back();
			stat.id = id;
			stat.resolution = "resolved";
			stat.fuzzy.min = 90;
			stat.all_mods.min = 100;
		}
		t.item->modifiers[0].selected = true;
		t.preset(Profile::quick);
		REQUIRE(t.filter("one"));
		CHECK(t.filter("one")->bounds.min.value_or(0) == 100);
		t.select(1);
		t.select(0);
		t.preset(Profile::broad);
		CHECK(t.filter("one")->disabled);
		REQUIRE(t.filter("two"));
		CHECK(t.filter("two")->bounds.min.value_or(0) == 90);
		t.preset(Profile::quick);
		CHECK_FALSE(t.filter("two"));
		CHECK_FALSE(t.filter("one")->disabled);
	}

	TEST_CASE("cooldown wakes on displayed seconds, not animation ticks")
	{
		auto budget = std::make_shared<TradeBudget>();
		Trade t(budget);
		auto now = Clock::now();
		t.search(now);
		trade::Reply rate;
		rate.revision = t.interest(Interest::search).revision;
		rate.retry_ms = 2500;
		rate.budget_observed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		rate.status = "Rate limited";
		t.deliver(Interest::search, std::move(rate), now);
		CHECK(budget->expiry(now) == now + 500ms);
		CHECK(budget->display(now).usage == 1);
		CHECK(budget->display(now + 500ms).usage == doctest::Approx(2. / 3));
		t.search(now + 500ms);
		CHECK_FALSE(t.fetching());
		CHECK(budget->expiry(now + 500ms) == now + 1500ms);
		CHECK_FALSE(budget->expiry(now + 2500ms));
		CHECK(budget->display(now + 2500ms).usage == 0);
	}

	TEST_CASE("trade links have an exact origin, a league and a search token")
	{
		auto live = trade_site("https://www.pathofexile.com/trade2/search/poe2/Test%20League/xyz", "german", true);
		REQUIRE(live);
		CHECK(live->key.size() == 64);
		CHECK(live->url == "https://pathofexile2.com/de/trade/search/poe2/Test%20League/xyz/live");
		auto id = "H4sIA_" + std::string(640, 'x');
		auto link = "https://www.pathofexile.com/trade2/search/poe2/League/" + id;
		auto encoded = trade_site(link, "english", true);
		REQUIRE(encoded);
		CHECK(encoded->url.ends_with("/" + id + "/live"));
		CHECK_FALSE(trade_site(link + std::string(trade::url_limit, 'x'), "english", false));
		CHECK_FALSE(trade_site("https://pathofexile2.com.example/trade/search/poe2/Test/a", "english", false));
		CHECK_FALSE(trade_site("https://www.pathofexile.com/trade2/search/poe2/Test/a%2fb", "english", false));
	}

	TEST_CASE("Evaluate freezes the selected recipe book and copy profiles preserve enabled rows")
	{
		Settings settings;
		auto& book = settings.profiles;
		book.rules.push_back({{Profile::custom, 1}, "Focused", {true}, -20, 40, false, {"explicit"}});
		book.next_id = 2;
		book.defaults[0] = {Profile::custom, 1};
		Trade t;
		t.inspect("Ring", true, settings);
		auto& op = std::get<trade::Inspect>(*t.interest(Interest::item).request);
		REQUIRE(op.recipes.size() == 1);
		CHECK(op.recipes.front().lower == -20);
		settings.profiles = {};
		trade::Reply result;
		result.revision = t.interest(Interest::item).revision;
		auto& item = result.item.emplace();
		item.profile = "nonunique";
		auto& row = item.modifiers.emplace_back();
		row.id = "one";
		row.resolution = "resolved";
		row.presets.push_back({1, true, {8, 14}});
		row.fuzzy.min = 9;
		t.deliver(Interest::item, std::move(result), Clock::now());
		CHECK(t.profile == ProfileId{Profile::custom, 1});
		REQUIRE(t.filter("one"));
		CHECK(t.filter("one")->bounds.min == 8);
		t.preset(Profile::broad);
		REQUIRE(t.filter("one"));
		CHECK(t.filter("one")->bounds.min == 9);
	}

	TEST_CASE("Inspect never treats missing Waystone evidence as a negative match")
	{
		Settings s;
		trade::Item stone;
		stone.rarity = "Rare";
		stone.ranking = "ready";
		stone.modifiers.emplace_back().section = "property";
		stone.modifiers.emplace_back().section = "pseudo";
		CHECK(summarize(stone, s).partial);
		stone.rarity = "Normal";
		CHECK_FALSE(summarize(stone, s).partial);

		for (int failure = 0; failure != 3; ++failure)
		{
			Trade t;
			t.inspect("Waystone", false, s);
			trade::Reply first;
			first.revision = t.interest(Interest::item).revision;
			first.item.emplace().ranking = "loading";
			first.item->base = "Waystone (Tier 11)";
			t.deliver(Interest::item, std::move(first), Clock::now());
			REQUIRE(t.busy(Interest::detail));
			trade::Reply detail;
			detail.revision = t.interest(Interest::detail).revision;
			if (failure == 0) detail.status = "Unavailable";
			if (failure == 1) detail.item.emplace().ranking = "loading";
			t.deliver(Interest::detail, std::move(detail), Clock::now());
			CHECK_FALSE(t.busy(Interest::detail));
			REQUIRE(t.item);
			CHECK(t.item->base == "Waystone (Tier 11)");
			CHECK(t.item->ranking == "unavailable");
			CHECK(summarize(*t.item, s).partial);
		}
	}

	TEST_CASE("partial item replies cannot promise a follow-up that was never scheduled")
	{
		for (bool evaluate : {false, true})
		{
			Trade t;
			t.inspect("Waystone", evaluate, Settings{});
			trade::Reply first;
			first.revision = t.interest(Interest::item).revision;
			first.item.emplace().ranking = "loading";
			first.status = "catalog_unavailable";
			t.deliver(Interest::item, std::move(first), Clock::now());
			REQUIRE(t.item);
			CHECK(t.item->ranking == "unavailable");
			CHECK(t.message == "catalog_unavailable");
			CHECK_FALSE(t.busy(Interest::detail));
			CHECK_FALSE(t.busy(Interest::estimate));
			CHECK_FALSE(t.busy(Interest::search));
		}
	}

	TEST_CASE("Inspect requests pending details once and warns only for matching known rolls")
	{
		Settings s;
		s.warnings.clear();
		s.warnings["chaos"].minimum = 30;
		Trade t;
		t.inspect("Waystone", false, s);
		trade::Reply reply;
		reply.revision = t.interest(Interest::item).revision;
		reply.item.emplace().ranking = "loading";
		t.deliver(Interest::item, std::move(reply), Clock::now());
		REQUIRE(t.busy(Interest::detail));
		auto& detail = std::get<trade::Inspect>(*t.interest(Interest::detail).request);
		CHECK(detail.wait_for_details);
		CHECK_FALSE(detail.evaluate);
		trade::Reply done;
		done.revision = t.interest(Interest::detail).revision;
		auto& item = done.item.emplace();
		item.ranking = "ready";
		item.modifiers.resize(2);
		for (auto& m : item.modifiers) m.warning = "chaos";
		item.modifiers[0].warning_roll = 29;
		CHECK(summarize(item, s).partial);
		CHECK(summarize(item, s).matches == 0);
		item.modifiers[0].warning_roll = 30;
		item.modifiers[1].warning_roll = 31;
		t.deliver(Interest::detail, std::move(done), Clock::now());
		CHECK_FALSE(t.busy(Interest::detail));
		REQUIRE(t.item);
		CHECK(summarize(*t.item, s).matches == 1);
		CHECK_FALSE(summarize(*t.item, s).partial);
		t.item->conditions.push_back("Unidentified");
		CHECK(summarize(*t.item, s).matches == 0);
	}

	TEST_CASE("Inspect groups a multiline affix but never borrows a roll from another occurrence")
	{
		trade::Item item;
		item.ranking = "ready";
		item.item_class = "Waystones";
		item.modifiers.resize(5);
		for (auto& row : item.modifiers)
		{
			row.group = 1;
			row.warning = "test";
		}
		item.modifiers[0].text = "71(70-79)% increased Ailment Threshold";
		item.modifiers[1].text = "72(70-79)% increased Stun Threshold (Local)";
		item.modifiers[2].group = 2;
		item.modifiers[2].text = "10(5-15)% more Life";
		item.modifiers[2].warning_roll = 10;
		item.modifiers[3].warning.clear();
		item.modifiers[3].text = "Unknown 1(1-2)";
		item.modifiers[4].section = "property";
		auto lines = warning_lines(item);
		REQUIRE(lines.size() == 3);
		CHECK(lines[0].label == "71% increased Ailment Threshold\n72% increased Stun Threshold (Local)");
		CHECK(lines[0].ranges == "70-79, 70-79");
		CHECK(lines[0].editable);
		CHECK(lines[1].index == 2);
		CHECK_FALSE(lines[2].editable);
		CHECK(lines[2].label == "Unknown 1(1-2)");
		item.ranking = "stale";
		lines = warning_lines(item);
		REQUIRE(lines.size() == 4);
		CHECK_FALSE(lines[0].editable);
		CHECK(lines[0].label == item.modifiers[0].text);
	}

	TEST_CASE("Evaluate restores only a settled draft, never another edit or an explicit search")
	{
		Trade t;
		auto now = Clock::now();
		t.inspect("ring", true, {});
		trade::Reply item;
		item.revision = t.interest(Interest::item).revision;
		item.league = "Standard";
		item.item.emplace().base = "Gold Ring";
		t.deliver(Interest::item, item, now);
		auto restore = [&]
		{
			auto& pending = t.interest(Interest::restore);
			REQUIRE(pending.request);
			CHECK_FALSE(t.fetching());
			CHECK_FALSE(t.expanded);
			trade::Reply result;
			result.revision = pending.revision;
			result.league = std::get<trade::Restore>(*pending.request).draft.league;
			return result;
		};
		auto first = restore();
		t.deliver(Interest::restore, first, now);
		CHECK_FALSE(t.busy(Interest::restore));
		CHECK_FALSE(t.results);
		CHECK(t.message.empty());
		CHECK(t.result_error.empty());
		t.changed();
		t.draft.league = "Test";
		t.reconcile_comparison(true);
		auto delayed = restore();
		CHECK(delayed.league == "Test");
		delayed.handle = 7;
		t.changed();
		t.draft.league = "Standard";
		t.reconcile_comparison(true);
		t.deliver(Interest::restore, delayed, now);
		CHECK_FALSE(t.results);
		auto prior = restore();
		prior.handle = 11;
		prior.listings.emplace_back().id = "a";
		t.deliver(Interest::restore, prior, now);
		REQUIRE(t.results);
		CHECK(t.expanded);
		CHECK(t.results->handle == 11);
		t.changed();
		t.reconcile_comparison(false);
		CHECK_FALSE(t.busy(Interest::restore));
		t.changed();
		t.reconcile_comparison(true);
		auto late = restore();
		late.handle = 12;
		t.search(now);
		t.deliver(Interest::restore, late, now);
		CHECK_FALSE(t.results);
		CHECK(t.busy(Interest::search));
		CHECK_FALSE(t.busy(Interest::restore));
		t.close();
		t.inspect("ring", false, {});
		item.revision = t.interest(Interest::item).revision;
		t.deliver(Interest::item, item, now);
		CHECK_FALSE(t.busy(Interest::restore));
	}

	TEST_CASE("trade reports account for transit and reject older or unstamped observations")
	{
		TradeBudget budget;
		auto now = Clock::now();
		trade::Reply report;
		report.budget_observed_ns =
			std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		report.retry_ms = 3500;
		budget.observe(report, now + 1s);
		CHECK(budget.retry_at() == now + 3500ms);
		CHECK(budget.display(now + 1s).seconds == 3);
		CHECK(budget.display(now + 1s).usage == doctest::Approx(.75));

		auto older = report;
		older.retry_ms = 8000;
		report.budget_observed_ns += 1'000'000'000;
		report.retry_ms = 2500;
		budget.observe(report, now + 1s);
		budget.observe(older, now + 1200ms);
		trade::Reply transport_error;
		transport_error.status = "disconnected";
		budget.observe(transport_error, now + 1300ms);
		CHECK(budget.expiry(now + 1300ms) == now + 1500ms);
		CHECK(budget.display(now + 1500ms).usage == doctest::Approx(.5));

		trade::Reply empty;
		empty.budget_observed_ns = report.budget_observed_ns + 500'000'000;
		budget.observe(empty, now + 1500ms);
		CHECK_FALSE(budget.expiry(now + 1500ms));
		CHECK(budget.display(now + 1500ms).seconds == 0);
	}

	TEST_CASE("trade gauge wakes only when the displayed maximum can change")
	{
		TradeBudget budget;
		auto now = Clock::now();
		trade::Reply report;
		report.budget_observed_ns =
			std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		report.windows = {{.25, 100}, {.75, 300}, {.75, 200}, {.5, 700}};
		budget.observe(report, now);
		CHECK(budget.expiry(now) == now + 300ms);
		CHECK(budget.display(now + 200ms).usage == .75);
		CHECK(budget.expiry(now + 300ms) == now + 700ms);
		CHECK(budget.display(now + 300ms).usage == .5);
		CHECK_FALSE(budget.expiry(now + 700ms));
		CHECK(budget.display(now + 700ms).usage == 0);
	}

} // namespace
