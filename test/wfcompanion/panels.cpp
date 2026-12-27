#include <chrono>
#include <expected>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <variant>
#include <doctest/doctest.h>

import retinue.wf.panels;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;
	using namespace std::chrono_literals;
	auto selection(Time now)
	{
		ScreenSample sample;
		sample.relic = RelicLabels{{warframe::Signal::selection, now, {}}, "lith", {}, {}};
		return sample;
	}

	TEST_CASE("relic prices update a mounted result and cannot repopulate a closed selection")
	{
		Relics model;
		PanelChecks checks;
		auto now = Clock::now();
		model.observe(selection(now), now);
		CHECK(model.reading());
		CHECK(model.era() == "lith");
		auto first = *model.opening();
		Recommendations rows{42, {{"Lith A1", 4, false, {}, 34}}, true};
		model.apply(first, rows, checks);
		REQUIRE(model.suggestions());
		CHECK(model.reading());
		model.observe(selection(now), now + 1s);
		rows.items.front().platinum = 9;
		rows.needs_prices = false;
		model.apply(first, rows, checks);
		CHECK(model.suggestions()->items.front().platinum == 9);
		CHECK_FALSE(model.reading());
		CHECK(checks.recommendations.checked != 0);
		model.observe({}, now + 2s);
		model.apply(first, rows, checks);
		CHECK_FALSE(model.suggestions());
		model.observe(selection(now + 3s), now + 3s);
		model.apply(first, rows, checks);
		CHECK_FALSE(model.suggestions());
		model.apply(*model.opening(), rows, checks);
		REQUIRE(model.suggestions());
		CHECK_FALSE(model.reading());
	}

	TEST_CASE("reward display preserves order and quantity, ignores ambiguous prices and expires once")
	{
		Relics model;
		PanelChecks checks;
		auto now = Clock::now();
		ScreenSample sample;
		sample.relic =
			RelicLabels{{warframe::Signal::rewards, now, {}}, {}, {"Part A", "2 Forma Blueprints", "Part B"}, {}};
		model.observe(sample, now);
		auto opening = *model.opening();
		RewardContext page;
		page.items.resize(3);
		page.items[0].label = "Part A";
		page.items[0].slug = "a";
		page.items[0].components.push_back({"a", "Part A", "items/images/a.png", 2, 1});
		page.items[1].label = "2 Forma Blueprints";
		page.items[2].label = "Part B";
		page.forma_blueprints = 4;
		page.needs_prices = true;
		auto mismatch = page;
		mismatch.items[0].label = "Other";
		CHECK_FALSE(model.apply(opening, mismatch, checks));
		REQUIRE(model.apply(opening, page, checks));
		REQUIRE(model.slots().size() == 3);
		CHECK(model.slots()[0].slug == "a");
		CHECK(model.slots()[1].forma);
		CHECK(model.slots()[2].slug.empty());
		CHECK(model.art().size() == 1);
		page.items[0].part = service::Sale{"a", 29, 60000};
		page.needs_prices = false;
		REQUIRE(model.apply(opening, page, checks));
		REQUIRE(model.context());
		CHECK(model.context()->items.front().part->platinum == 29);
		model.tick(now + 16s, checks);
		model.observe(sample, now + 16s);
		CHECK(model.art().empty());
		CHECK_FALSE(model.context());
		CHECK(model.slots().empty());
		CHECK_FALSE(model.apply(opening, page, checks));
	}

	warframe::ui::Hover hover(char const* title)
	{
		return {title, 45, 1440, 900, {1, 2, 3, 4}, {5, 6, 7, 8}, 1};
	}

	service::KioskInventory inventory()
	{
		service::KioskInventory rows;
		service::KioskInventory::Badges badges{false, true, false};
		rows.items.push_back({"Part A", 45, "a", badges, {}});
		rows.items.push_back({"Part B", 45, "b", badges, {}});
		rows.items.push_back({"Built component", 45, {}, badges, {}});
		return rows;
	}

	TEST_CASE("prewarming is single flight; hover selects badges immediately and quotes by slug")
	{
		ScreenSample sample;
		PanelChecks checks;
		Ducats model;
		auto now = Clock::now();
		sample.accept({true, hover("PART B")}, now);
		model.observe(sample, now, checks);
		auto query = model.next(now);
		REQUIRE(query.has_value());
		CHECK(std::holds_alternative<service::ReadKiosk>(*query));
		model.receive(inventory(), now, checks);
		REQUIRE(model.tag().has_value());
		REQUIRE(model.tag()->parent.has_value());
		CHECK(model.tag()->parent->mastered);
		CHECK(model.tag()->loading);
		auto quote = model.next(now + 80ms);
		REQUIRE(quote.has_value());
		CHECK(std::get<service::ReadQuote>(*quote).slug == "b");
		sample.accept({true, hover("Part A")}, now + 100ms);
		model.observe(sample, now + 100ms, checks);
		CHECK_FALSE(model.next(now + 180ms));
		model.receive(service::Sale{"b", 9, 60000}, now + 190ms, checks);
		CHECK_FALSE(model.tag()->platinum);
		auto next = model.next(now + 200ms);
		REQUIRE(next.has_value());
		CHECK(std::get<service::ReadQuote>(*next).slug == "a");
		model.receive(service::Sale{"a", 7, 60000}, now + 250ms, checks);
		CHECK(model.tag()->platinum == 7);
		auto refresh = model.next(now + 61s);
		REQUIRE(refresh.has_value());
		CHECK(std::get<service::ReadQuote>(*refresh).slug == "a");
		model.receive(service::Sale{"b", 10, 60000}, now + 61s, checks);
		CHECK(checks.market.failing);
		CHECK(model.tag()->platinum == 7);
		sample.accept({true, hover("Built component")}, now + 62s);
		model.observe(sample, now + 62s, checks);
		REQUIRE(model.tag()->parent.has_value());
		CHECK_FALSE(model.tag()->listed);
		CHECK_FALSE(model.tag()->platinum);
		CHECK_FALSE(sample.expire(now + 62s + 349ms));
		CHECK(sample.expire(now + 62s + 350ms));
		model.observe(sample, now + 63s, checks);
		CHECK_FALSE(model.tag());
	}

	TEST_CASE("ambiguous owned components never inherit prices or badges")
	{
		ScreenSample sample;
		PanelChecks checks;
		Ducats model;
		auto now = Clock::now();
		sample.accept({true, hover("PART A")}, now);
		model.observe(sample, now, checks);
		REQUIRE(model.next(now).has_value());
		auto items = inventory();
		items.items.push_back({"Part A", 45, {}, {}, {}});
		model.receive(items, now, checks);
		CHECK(checks.inventory.checked);
		CHECK_FALSE(checks.inventory.failing);
		CHECK(checks.match.failing);
		CHECK_FALSE(model.tag()->listed);
		CHECK_FALSE(model.tag()->parent);
		sample.accept({true, {}}, now + 20ms);
		model.observe(sample, now + 20ms, checks);
		CHECK_FALSE(model.tag());
	}

	TEST_CASE("kiosk matching needs a fresh hover and can recover without an inventory request")
	{
		ScreenSample sample;
		PanelChecks checks;
		Ducats model;
		auto now = Clock::now();
		sample.accept({true, hover("Missing")}, now);
		model.observe(sample, now, checks);
		REQUIRE(model.next(now));
		model.receive(inventory(), now + 10ms, checks);
		CHECK(checks.inventory.checked);
		CHECK_FALSE(checks.inventory.failing);
		model.observe(sample, now + 20ms, checks);
		CHECK_FALSE(checks.match.checked);
		sample.accept({true, hover("Missing")}, now + 100ms);
		model.observe(sample, now + 100ms, checks);
		CHECK(checks.match.failing);
		CHECK_FALSE(model.tag()->parent);
		sample.accept({true, hover("Part B")}, now + 200ms);
		model.observe(sample, now + 200ms, checks);
		CHECK_FALSE(checks.match.failing);
		CHECK(checks.match.failed);
		REQUIRE(model.tag()->parent);
		CHECK(model.tag()->parent->mastered);
	}

	TEST_CASE("failed quotes back off without losing metadata or preventing a retry")
	{
		ScreenSample sample;
		PanelChecks checks;
		Ducats model;
		auto now = Clock::now();
		sample.accept({true, hover("Part A")}, now);
		model.observe(sample, now, checks);
		REQUIRE(model.next(now).has_value());
		model.receive(inventory(), now, checks);
		REQUIRE(model.next(now + 100ms).has_value());
		model.receive(std::unexpected(service::Fault::timeout), now + 31s, checks);
		CHECK(checks.market.failing);
		REQUIRE(model.tag().has_value());
		CHECK_FALSE(model.tag()->platinum);
		auto next = model.next(now + 42s);
		REQUIRE(next.has_value());
		CHECK(std::get<service::ReadQuote>(*next).slug == "a");
		model.receive(service::Sale{"a", 7, 60000}, now + 43s, checks);
		CHECK_FALSE(checks.market.failing);
		CHECK(model.tag()->platinum == 7);
	}
} // namespace
