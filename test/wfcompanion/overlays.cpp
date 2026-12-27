#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.wf.host;

namespace
{
	using namespace retinue;
	using namespace retinue::wf;

	TEST_CASE("only reward openings pulse while labels are pending and late scans cannot reopen them")
	{
		using namespace std::chrono_literals;
		auto now = Clock::now();
		Opening reward{warframe::Signal::rewards, now, {}};
		Opening selection{warframe::Signal::selection, now + 16s, {}};
		Relics relics;
		Ducats ducats;
		Interaction interaction;
		ScreenSample screen;
		PanelChecks checks;
		auto publish = [&](Opening opening, Time t)
		{
			screen.reconcile(opening);
			relics.observe(screen, t);
			interaction.update(relics, ducats);
		};
		publish(reward, now);
		REQUIRE(interaction.model.relic());
		CHECK(interaction.model.relic()->kind == RelicPanel::Kind::loading);
		auto art = test::take(open_art(TEST_ART));
		auto tree = interaction.model.compose(art, {960, 540});
		(void)test::take(tree.update(now, true));
		CHECK_FALSE(tree.deadline());
		(void)test::take(tree.update(now + 1ms));
		REQUIRE(tree.deadline());
		CHECK(*tree.deadline() == now + 17ms);
		(void)test::take(tree.update(now + 2ms, true));
		CHECK_FALSE(tree.deadline());
		interaction.toggle();
		CHECK_FALSE(interaction.model.interactive());
		auto pending = relics.revision();
		screen.relic = RelicLabels{{warframe::Signal::selection, now - 1s, {}}, "axi", {}, {}};
		publish(reward, now + 50ms);
		CHECK(relics.revision() == pending);
		CHECK_FALSE(screen.relic);
		screen.relic = RelicLabels{reward, {}, {"Forma Blueprint"}, {}};
		publish(reward, now + 200ms);
		REQUIRE(interaction.model.relic());
		CHECK(interaction.model.relic()->kind == RelicPanel::Kind::rewards);
		CHECK(interaction.available());
		relics.tick(now + 15s, checks);
		publish(reward, now + 15s);
		CHECK_FALSE(interaction.model.relic());
		publish(selection, now + 16s);
		CHECK_FALSE(interaction.model.relic());
		CHECK_FALSE(screen.pending_reward);
		screen.relic = RelicLabels{selection, {}, {}, Error{Errc::decode, "selection unavailable"}};
		publish(selection, now + 17s);
		CHECK(relics.error().has_value());
		CHECK_FALSE(interaction.model.relic());
		screen.relic = RelicLabels{selection, "lith", {}, {}};
		publish(selection, now + 18s);
		CHECK_FALSE(relics.error());
		CHECK(relics.reading());
		CHECK(relics.era() == "lith");
		reward.observed = now + 40s;
		publish(reward, now + 40s);
		REQUIRE(interaction.model.relic());
		relics.tick(now + 56s, checks);
		screen.relic = RelicLabels{reward, {}, {"Forma Blueprint"}, {}};
		publish(reward, now + 56s);
		CHECK_FALSE(interaction.model.relic());
		reward.observed = now + 80s;
		screen.relic = RelicLabels{reward, {}, {}, Error{Errc::decode, "reward unavailable"}};
		publish(reward, now + 81s);
		REQUIRE(interaction.model.relic());
		CHECK(interaction.model.relic()->kind == RelicPanel::Kind::message);
		CHECK_FALSE(interaction.available());
		auto failed = relics.revision();
		publish(reward, now + 87s);
		CHECK(relics.revision() == failed);
		screen.relic = RelicLabels{reward, {}, {"Forma Blueprint"}, {}};
		publish(reward, now + 90s);
		relics.tick(now + 90s, checks);
		publish(reward, now + 90s);
		CHECK_FALSE(interaction.model.relic());
	}

	TEST_CASE("dismissal survives late prices until a new opening, passive surfaces do not intercept input")
	{
		wf::Interaction interaction;
		Relics relics;
		Ducats ducats;
		PanelChecks checks;
		ScreenSample screen;
		auto now = Clock::now();
		screen.relic = RelicLabels{{warframe::Signal::selection, now, {}}, "axi", {}, {}};
		relics.observe(screen, now);
		interaction.update(relics, ducats);
		CHECK_FALSE(interaction.model.relic());
		interaction.toggle();
		CHECK_FALSE(interaction.model.interactive());
		Recommendations rows{0, {{"Axi K1", 1, false, {}, 45}}, true};
		auto respond = [&]
		{
			relics.apply(*relics.opening(), rows, checks);
			interaction.update(relics, ducats);
		};
		respond();
		auto art = test::take(open_art(TEST_ART));
		auto root = interaction.model.compose(art, {960, 540});
		compute::Executor executor(2);
		ui::Surface surface({960, 540});
		auto buffer = test::take(paint::Buffer::allocate({960, 540}));
		auto draw = [&]
		{
			compute::Graph graph;
			auto target =
				test::take(surface.draw(graph, std::move(buffer), test::take(root.update()), {960, 540}, art->fonts));
			auto frame = test::take(test::run(executor, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			buffer = std::move(frame).release();
		};
		draw();
		REQUIRE(surface.accepted()->input_regions().empty());
		interaction.toggle();
		draw();
		auto outside = surface.accepted()->hit({10, 400});
		auto panel = surface.accepted()->hit({620, 48});
		REQUIRE(outside);
		REQUIRE(panel);
		CHECK_FALSE(root.activate(*panel));
		CHECK(interaction.model.interactive());
		REQUIRE(root.activate(*outside));
		CHECK_FALSE(interaction.model.interactive());
		REQUIRE(interaction.available());
		interaction.toggle();
		draw();
		auto close = surface.accepted()->hit({910, 44});
		REQUIRE(close);
		CHECK(surface.accepted()->scroll_at({600, 102}));
		REQUIRE(root.activate(*close));
		draw();
		CHECK(surface.accepted()->input_regions().empty());
		CHECK_FALSE(interaction.model.interactive());
		rows.items.front().platinum = 4;
		rows.needs_prices = false;
		respond();
		CHECK_FALSE(interaction.model.relic());
		screen.relic->opening.observed = ++now;
		relics.observe(screen, now);
		respond();
		CHECK(interaction.available());
	}

	TEST_CASE("relic hints and scrolling repair the complete viewport on reused and rotated buffers")
	{
		auto art = test::take(open_art(TEST_ART));
		compute::Executor executor(2);
		for (auto scale : {1., 1.25})
			for (bool images : {false, true})
			{
				CAPTURE(scale);
				CAPTURE(images);
				auto rows = std::make_shared<std::vector<Suggestion>>();
				for (unsigned i = 0; i < 8; ++i)
				{
					rows->push_back({i + 1, "Lith B" + std::to_string(i), images ? "1x" : "0x", "--",
						images ? "25" : "0", images && i % 3 == 0, !images && i % 3 == 0});
				}
				auto panel = std::make_shared<RelicPanel>();
				panel->kind = RelicPanel::Kind::suggestions;
				panel->traces = "0";
				panel->suggestions = rows;
				Overlay model;
				model.relic.set(panel);
				auto view = Viewport{800, 480, scale};
				auto root = model.compose(art, view);
				auto fresh = [&]
				{
					return test::take(paint::Buffer::allocate({int(800 * scale), int(480 * scale)}));
				};
				auto render = [&](ui::Surface& surface, ui::ViewTree& tree, paint::Buffer& buffer)
				{
					compute::Graph graph;
					auto target = test::take(
						surface.draw(graph, std::move(buffer), test::take(tree.update()), {800, 480}, art->fonts));
					auto frame = test::take(test::run(executor, std::move(graph), target).second.get());
					REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
					buffer = std::move(frame).release();
				};
				ui::Surface surface({int(800 * scale), int(480 * scale)}, scale);
				auto a = fresh(), b = fresh();
				auto check = [&](paint::Buffer& buffer, bool scrolling = false)
				{
					render(surface, root, buffer);
					ui::Surface reference({int(800 * scale), int(480 * scale)}, scale);
					auto clean = fresh();
					auto current = model.compose(art, view);
					render(reference, current, clean);
					CAPTURE(model.scroll());
					CAPTURE(model.interactive());
					// Even at 1x the grid has half-pixel cells. Partial replay may
					// round coverage one RGB level differently; opacity must match.
					auto tolerance = scrolling ? 1u : 0u;
					unsigned max_alpha{}, max_rgb{};
					std::size_t worst{};
					auto actual = buffer.pixels(), expected = clean.pixels();
					REQUIRE(actual.size() == expected.size());
					for (std::size_t i = 0; i < actual.size(); ++i)
					{
						if (actual[i] == expected[i]) continue;
						for (auto shift : {0, 8, 16, 24})
						{
							unsigned a = (actual[i] >> shift) & 255, b = (expected[i] >> shift) & 255;
							auto& peak = shift == 24 ? max_alpha : max_rgb;
							auto diff = std::max(a, b) - std::min(a, b);
							if (diff > peak)
							{
								peak = diff;
								worst = i;
							}
						}
					}
					CAPTURE(worst % int(800 * scale));
					CAPTURE(worst / int(800 * scale));
					CAPTURE(actual[worst]);
					CAPTURE(expected[worst]);
					CHECK(max_alpha == 0);
					CHECK(max_rgb <= tolerance);
				};
				for (auto* buffer : {&a, &a, &b, &b, &a})
				{
					model.interactive.set(!model.interactive());
					check(*buffer);
				}
				auto scroll = surface.accepted()->scroll_at({350, 66});
				REQUIRE(scroll);
				CHECK(scroll->maximum == doctest::Approx(136));
				CHECK_FALSE(surface.accepted()->scroll_at({350, 65}));
				CHECK_FALSE(surface.accepted()->scroll_at({350, 207}));
				model.scroll.set(31);
				check(a, true);
				model.scroll.set(136);
				check(b, true);
				model.scroll.set(0);
				check(a, true);
			}
	}

	TEST_CASE("Forma-only rewards use the inventory count without requiring a market listing")
	{
		auto now = Clock::now();
		Relics relics;
		ScreenSample screen;
		screen.relic = RelicLabels{{warframe::Signal::rewards, now, {}}, {}, {"2 X Forma Blueprint"}, {}};
		relics.observe(screen, now);
		CHECK(project(relics)->rewards.front().stock.empty());
		RewardContext page;
		page.items.emplace_back().label = "2 X Forma Blueprint";
		page.forma_blueprints = 0;
		PanelChecks checks;
		REQUIRE(relics.apply(*relics.opening(), page, checks));
		auto model = project(relics);
		CHECK(model->rewards.front().stock == "0/1");
		CHECK(model->rewards.front().name == "2 X Forma Blueprint");
		CHECK(model->rewards.front().platinum == 2);
	}

	TEST_CASE("rewards keep fixed vertical rhythm and centered partial squads")
	{
		auto art = test::take(open_art(TEST_ART));
		compute::Executor pool(2);
		for (auto viewport : {Viewport{1920, 1080}, Viewport{2560, 1440}})
		{
			Overlay model;
			model.interactive.set(true);
			auto tree = model.compose(art, viewport);
			for (int count : {1, 2, 3, 4})
			{
				CAPTURE(count);
				auto panel = std::make_shared<RelicPanel>();
				panel->kind = RelicPanel::Kind::rewards;
				panel->rewards.resize(count);
				for (auto& card : panel->rewards) card.name = "Gara Prime Systems Blueprint";
				model.relic.set(panel);
				compute::Graph graph;
				auto layout = ui::arrange(
					graph, test::take(tree.update()), {double(viewport.width), double(viewport.height)}, art->fonts);
				auto root = test::take(test::run(pool, std::move(graph), layout).second.get());
				auto bounds = root->ink->bounds();
				CHECK(bounds.height == doctest::Approx(325));
				CHECK(bounds.x + bounds.width / 2 == doctest::Approx(viewport.width / 2.));
				CHECK(bounds.y == doctest::Approx(viewport.height * 630. / 1080 + 15));
				// The list of card placements occupies one slot per player even
				// when fewer than four relics are offered.
				double strip{};
				auto scan = [&](auto self, ui::Layout const& view) -> void
				{
					if (view->size.height == 256) strip = std::max(strip, view->size.width);
					for (auto& child : view->children) self(self, child);
				};
				scan(scan, root);
				REQUIRE(strip > 0);
				auto slot = (bounds.width - 18 - 7 * (count == 4 ? 3 : 0)) / 4;
				CHECK(strip == doctest::Approx(slot * count + 7 * (count - 1)));
			}
		}
	}

	TEST_CASE("slots stay in screen order with partial, repeated and out of order replies")
	{
		RewardContext context;
		auto& b = context.items.emplace_back();
		b.slug = "b";
		b.part = service::Sale{"b", 12, 100};
		auto& a = context.items.emplace_back();
		a.slug = "a";
		a.crafted = false;
		a.components.push_back({"a", "First", {}, 1, 0});
		a.components.push_back({"c", "Third", {}, 1, 0});
		RewardSlot slots[]{
			{"A", "a", false, 15}, {"B", "b", false, 100}, {"Unknown", "", false, {}}, {"B", "b", false, 100}};
		auto model = project(slots, &context);
		REQUIRE(model->rewards.size() == 4);
		auto& cards = model->rewards;
		CHECK(cards[0].stock == "0/1");
		CHECK(cards[0].crafted == false);
		CHECK_FALSE(cards[0].platinum);
		CHECK(cards[0].ducats == 15);
		REQUIRE(cards[0].parts.size() == 2);
		CHECK(cards[0].parts[0].current);
		CHECK_FALSE(cards[0].parts[1].current);
		CHECK(cards[1].platinum == 12);
		CHECK(cards[1].best);
		CHECK(cards[2].stock.empty());
		CHECK_FALSE(cards[2].crafted);
		CHECK_FALSE(cards[2].best);
		CHECK(cards[3].best);
	}

	TEST_CASE("kiosk display uses physical geometry and clears stale badges on resize and dismissal")
	{
		auto art = test::take(open_art(TEST_ART));
		compute::Executor executor(2);
		Overlay model;
		model.tooltip.set(PriceTag{{"A", 15, 1280, 720, {60, 10, 420, 180}, {70, 20, 140, 60}, 1},
			Badges{true, true, false}, false, {}, false});
		auto view = model.compose(art, {640, 360, 2});
		ui::Surface surface({1280, 720}, 2);
		auto buffer = test::take(paint::Buffer::allocate({1280, 720}));
		auto draw = [&]
		{
			compute::Graph graph;
			auto target =
				test::take(surface.draw(graph, std::move(buffer), test::take(view.update()), {640, 360}, art->fonts));
			auto frame = test::take(test::run(executor, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			buffer = std::move(frame).release();
			return std::ranges::count_if(buffer.pixels(), [](auto p) { return p != 0; });
		};
		auto badges = draw();
		REQUIRE(badges > 40);
		for (int y = 0; y < 720; ++y)
			for (int x = 0; x < 1280; ++x)
				if (buffer.pixels()[y * buffer.stride() + x]) REQUIRE((x >= 148 && x < 380 && y >= 20 && y < 60));
		auto tag = *model.tooltip();
		tag.platinum = 8;
		tag.listed = true;
		model.tooltip.set(tag);
		CHECK(draw() > badges);
		tag.hover.width = 1200;
		model.tooltip.set(tag);
		CHECK(draw() == 0);
		tag.hover.width = 1280;
		model.tooltip.set(tag);
		CHECK(draw() > 0);
		model.tooltip.set({});
		CHECK(draw() == 0);
	}

	using namespace std::chrono_literals;

	struct RelicFixture
	{
		Time start{};
		Signals signals;
		RelicRecovery recovery;
		PanelChecks checks;
		Relics relics;

		void publish(Time now)
		{
			ScreenSample screen;
			screen.relic = recovery.result;
			screen.reconcile(signals.relic);
			relics.observe(screen, now);
			relics.settle(signals, recovery, now);
		}

		void event(Time now, char const* line)
		{
			auto previous = signals.relic;
			signals.apply({now, {}, 90, line});
			if (signals.relic != previous) recovery = {};
			publish(now);
		}

		void select(Time now)
		{
			event(now, "ThemedProjectionManager.lua: LoadingCompleteEnd");
		}

		void recommend(Time now)
		{
			REQUIRE(signals.relic);
			REQUIRE(recovery.complete(signals, RelicLabels{*signals.relic, "lith", {}, {}, true}, checks, now));
			publish(now);
			REQUIRE(relics.reading());
			CHECK(signals.last_era.empty());
			relics.apply(*signals.relic, Recommendations{42, {{"Lith A1", 1, false, {}, 34}}, true}, checks);
			relics.settle(signals, recovery, now);
		}

		void unreadable(Time now)
		{
			recovery.complete(signals, std::unexpected(Error{Errc::decode, "unreadable"}), checks, now);
			publish(now);
		}

		void rewards(Time now, std::vector<std::string> names)
		{
			REQUIRE(signals.relic);
			REQUIRE(
				recovery.complete(signals, RelicLabels{*signals.relic, {}, std::move(names), {}, true}, checks, now));
			publish(now);
		}

		void unidentified(Time now)
		{
			RewardContext page;
			page.items.resize(1);
			page.items.front().label = "Unmatched text";
			REQUIRE(relics.apply(*signals.relic, std::move(page), checks));
			relics.settle(signals, recovery, now);
		}
	};

	TEST_CASE("only a successful era can recover a failed post-reward selection within 23 seconds")
	{
		RelicFixture f;
		f.select(f.start);
		f.recommend(f.start + 1s);
		f.event(f.start + 2s, "InitMapping for all devices with bindings");
		REQUIRE(!f.signals.relic);
		auto reward = f.start + 5s;
		f.event(reward, "Got rewards");
		f.rewards(reward + 1s, {"Forma Blueprint"});
		Time next{};
		SUBCASE("inside the window")
		{
			next = reward + 5s;
		}
		SUBCASE("at the boundary")
		{
			next = reward + 23s;
		}
		f.select(next);
		f.unreadable(next + 1s);
		CHECK(f.recovery.due == next + 2s);
		CHECK_FALSE(f.relics.reading());
		f.unreadable(next + 2s);
		CHECK(f.checks.selection_ocr.failing);
		if (next == reward + 23s)
		{
			CHECK_FALSE(f.relics.reading());
			CHECK_FALSE(project(f.relics));
			return;
		}
		REQUIRE(f.relics.reading());
		CHECK(f.relics.era() == "lith");
		f.relics.apply(*f.signals.relic, Recommendations{23, {{"Lith B2", 2, false, {}, 45}}, false}, f.checks);
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->traces == "23");
	}

	TEST_CASE("a dismissed selection ignores repeats and late prices until a real boundary")
	{
		RelicFixture f;
		f.select(f.start);
		f.recommend(f.start + 1s);
		Interaction input;
		Ducats ducats;
		input.update(f.relics, ducats);
		input.toggle();
		input.model.dismiss();
		REQUIRE(input.dismissed());
		auto dismissed = *input.dismissed();
		f.signals.dismiss(dismissed);
		f.select(f.start + 3s);
		CHECK_FALSE(f.signals.relic);
		CHECK_FALSE(f.relics.pending());
		f.relics.apply(dismissed, Recommendations{}, f.checks);
		input.update(f.relics, ducats);
		CHECK_FALSE(input.available());
		SUBCASE("close then reopen")
		{
			f.event(f.start + 4s, "InitMapping for all devices with bindings");
		}
		SUBCASE("reward then reopen")
		{
			f.event(f.start + 4s, "Got rewards");
		}
		f.select(f.start + 5s);
		f.signals.dismiss(dismissed);
		REQUIRE(f.signals.relic);
		CHECK(f.signals.relic->observed == f.start + 5s);
	}

	TEST_CASE("a failed reward scan releases deduplication only for the matching opening")
	{
		RelicFixture f;
		f.event(f.start, "Got rewards");
		auto first = f.signals.relic;
		f.unreadable(f.start + 1s);
		CHECK(f.recovery.due == f.start + 2500ms);
		f.event(f.start + 2s, "Got rewards");
		CHECK(f.signals.relic == first);
		f.unreadable(f.start + 3s);
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::message);
		CHECK_FALSE(f.signals.last_reward);
		auto next = f.start + 10s;
		f.signals.apply({next, {}, 90, "Got rewards"});
		REQUIRE(f.signals.relic != first);
		f.relics.settle(f.signals, f.recovery, next);
		REQUIRE(f.signals.last_reward);
		CHECK(f.signals.last_reward->observed == next);
		f.recovery = {};
		f.rewards(next + 1s, {"Forma Blueprint"});
		f.event(next + 5s, "Got rewards");
		REQUIRE(f.signals.relic);
		CHECK(f.signals.relic->observed == next);
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::rewards);
		CHECK_FALSE(f.checks.rewards_ocr.failing);
	}

	TEST_CASE("OCR recognizes Forma blueprint misreads without a market listing")
	{
		for (auto label : {"F0rma Blueprnt", "Forma Blueprnt", "2 X F0RMA BLUEPRINTS", "2 Forma Blueprint"})
		{
			CAPTURE(label);
			RelicFixture f;
			f.event(f.start, "Got rewards");
			f.rewards(f.start + 1s, {label});
			REQUIRE(project(f.relics));
			CHECK(project(f.relics)->kind == RelicPanel::Kind::rewards);
			RewardContext page;
			page.items.emplace_back().label = label;
			page.forma_blueprints = 0;
			REQUIRE(f.relics.apply(*f.signals.relic, std::move(page), f.checks));
			auto panel = project(f.relics);
			REQUIRE(panel);
			REQUIRE(panel->rewards.size() == 1);
			CHECK(panel->rewards.front().stock == "0/1");
			CHECK(panel->rewards.front().platinum == 2);
		}
	}

	TEST_CASE("unrelated blueprints and ambiguous Forma OCR still need identification")
	{
		RelicFixture f;
		f.event(f.start, "Got rewards");
		f.rewards(f.start + 1s, {"Saryn Prime Blueprint", "F0rma", "Umbra Forma Blueprint", "F0rma Blueprints Prime"});
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::loading);
	}

	TEST_CASE("unmatched OCR waits for identification and shares the single reward retry")
	{
		RelicFixture f;
		f.event(f.start, "Got rewards");
		f.rewards(f.start + 1s, {"Unmatched text"});
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::loading);
		f.unidentified(f.start + 2s);
		CHECK(f.checks.reward_data.failing);
		CHECK(f.recovery.due == f.start + 3500ms);
		CHECK(f.signals.last_reward.has_value());
		CHECK_FALSE(f.relics.pending());
		CHECK_FALSE(f.relics.error());
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::loading);
		SUBCASE("a second miss shows an error and permits a fresh signal")
		{
			f.rewards(f.start + 4s, {"Unmatched text"});
			f.unidentified(f.start + 5s);
			CHECK_FALSE(f.recovery.due);
			CHECK_FALSE(f.signals.last_reward);
			REQUIRE(project(f.relics));
			CHECK(project(f.relics)->kind == RelicPanel::Kind::message);
			CHECK(project(f.relics)->rewards.empty());
			f.publish(f.start + 6s);
			CHECK_FALSE(f.relics.pending());
			f.event(f.start + 7s, "Got rewards");
			REQUIRE(f.signals.relic);
			CHECK(f.signals.relic->observed == f.start + 7s);
		}
		SUBCASE("a partial match preserves slot order and the original expiry")
		{
			f.rewards(f.start + 4s, {"Unmatched text", "Part A"});
			RewardContext page;
			page.items.resize(2);
			page.items[0].label = "Unmatched text";
			page.items[1].label = "Part A";
			page.items[1].slug = "part_a";
			page.items[1].ducats = 45;
			REQUIRE(f.relics.apply(*f.signals.relic, std::move(page), f.checks));
			f.relics.settle(f.signals, f.recovery, f.start + 5s);
			CHECK_FALSE(f.checks.reward_data.failing);
			auto panel = project(f.relics);
			REQUIRE(panel);
			REQUIRE(panel->rewards.size() == 2);
			CHECK(panel->rewards[0].name == "Unmatched text");
			CHECK(panel->rewards[1].ducats == 45);
			f.relics.tick(f.start + 15s, f.checks);
			CHECK_FALSE(project(f.relics));
			f.event(f.start + 20s, "Got rewards");
			REQUIRE(f.signals.relic);
			CHECK(f.signals.relic->observed == f.start);
		}
	}

	TEST_CASE("an unreadable first frame and an unmatched second frame do not request a third")
	{
		RelicFixture f;
		f.event(f.start, "Got rewards");
		f.unreadable(f.start + 1s);
		f.rewards(f.start + 3s, {"Unmatched text"});
		f.unidentified(f.start + 4s);
		CHECK_FALSE(f.recovery.due);
		CHECK_FALSE(f.signals.last_reward);
		REQUIRE(project(f.relics));
		CHECK(project(f.relics)->kind == RelicPanel::Kind::message);
	}

	TEST_CASE("a pending scan may time out without suppressing the next reward or accepting late labels")
	{
		RelicFixture f;
		f.event(f.start, "Got rewards");
		REQUIRE(f.relics.awaiting_labels());
		f.relics.tick(f.start + 15s, f.checks);
		f.relics.settle(f.signals, f.recovery, f.start + 15s);
		CHECK_FALSE(f.signals.last_reward);
		f.rewards(f.start + 16s, {"Forma Blueprint"});
		CHECK_FALSE(project(f.relics));
		CHECK_FALSE(f.relics.pending());
		f.event(f.start + 17s, "Got rewards");
		CHECK(f.relics.awaiting_labels());
	}
} // namespace
