#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>
import retinue.poe2.companion.overlay;
import retinue.test;
import retinue.controls;
import retinue.surface;

namespace
{
	using namespace retinue::poe2::companion;

	struct PlayerDirectory
	{
		std::filesystem::path root;
		PlayerDirectory()
		{
			auto pattern = (std::filesystem::temp_directory_path() / "retinue-player-XXXXXX").string();
			REQUIRE(::mkdtemp(pattern.data()));
			root = pattern;
		}
		~PlayerDirectory()
		{
			std::error_code ec;
			std::filesystem::remove_all(root, ec);
		}
	};

	void finish_save(Panels& p, retinue::compute::Executor& pool)
	{
		using namespace std::chrono_literals;
		REQUIRE(p.model->saving);
		retinue::session::Poll poll;
		std::optional<Time> until = Clock::now() + 5s;
		p.watch(poll, until, Clock::now());
		REQUIRE(poll.wait(until));
		p.advance(pool, Clock::now());
	}

	TEST_CASE("filter edits cancel a pending search and a retired draft cannot change its successor")
	{
		Panels p(Workspace{});
		p.shortcut(Shortcut::market);
		p.action (&Model::search)();
		CHECK_FALSE(p.model->front().trade_view.fetching());
		p.model.update(
			[](Model& m)
			{
				m.front().trade_view.draft.base = "Gold Ring";
				return true;
			});
		auto lower = p.field(price_min);
		auto upper = p.field(price_max);
		p.action (&Model::search)();
		CHECK(p.model->front().trade_view.fetching());
		lower.set("9");
		CHECK_FALSE(p.model->front().trade_view.fetching());
		CHECK(p.model->front().trade_view.draft.price.min.value_or(0) == 9.);
		upper.set("2");
		CHECK(p.model->front().invalid);
		upper.set("20");
		CHECK_FALSE(p.model->front().invalid);
		p.shortcut(Shortcut::close);
		p.shortcut(Shortcut::market);
		upper.set("40");
		CHECK_FALSE(p.model->front().trade_view.draft.price.max);
	}

	TEST_CASE("Market edits the visible group and keeps the draft valid when a picker is cancelled")
	{
		Model m{Workspace{}};
		m.open(Panel::market);
		auto& t = m.front().trade_view;
		auto select = [&](std::string id)
		{
			trade::Reply result;
			result.revision = t.interest(Interest::catalog).revision;
			result.choices.push_back({id, "Life", "explicit", {}, true, {}});
			t.deliver(Interest::catalog, std::move(result), Clock::now());
			m.choose(0);
		};
		m.pick(Picker::stat);
		select("explicit.life");
		auto& groups = t.draft.groups;
		REQUIRE(groups.size() == 1);
		m.add_group();
		m.back();
		CHECK(groups.size() == 1);
		CHECK_FALSE(t.adding_group);
		m.add_group();
		select("explicit.life");
		REQUIRE(groups.size() == 2);
		CHECK(t.active_group == 1);
		m.pick(Picker::group_mode);
		REQUIRE(t.catalog);
		REQUIRE(t.catalog->choices.size() == 4);
		m.choose(3);
		CHECK(groups[1].mode == "count");
		CHECK(groups[1].count.min == 1);
		m.front().fields.try_emplace(count_min, "2");
		m.edited(count_min, Clock::now());
		CHECK(m.front().invalid);
		m.front().fields.at(count_min).set("1");
		m.edited(count_min, Clock::now());
		CHECK_FALSE(m.front().invalid);
		m.front().fields.try_emplace(market_min, "25");
		m.edited(market_min, Clock::now());
		CHECK(groups[1].filters[0].bounds.min == 25);
		CHECK_FALSE(groups[0].filters[0].bounds.min);
		m.toggle_stat(0);
		CHECK(groups[1].filters[0].disabled);
		m.select_group(0);
		m.remove_stat(0);
		REQUIRE(groups.size() == 1);
		CHECK(t.active_group == 0);
		CHECK(groups[0].mode == "count");
	}

	TEST_CASE("Market picker cancellation retires only the query, not invalid draft bounds")
	{
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::market);
				auto& draft = m.market.trade_view.draft;
				draft.base = "Gold Ring";
				draft.groups.push_back({"and", {{"explicit.life", {}, "", false}}, {}});
				return true;
			});
		p.field(price_min).set("1.50");
		p.field(price_max).set("-");
		p.field(market_min).set("2e");
		auto& window = p.model->market;
		SUBCASE("Escape cancels a pending base replacement and restores the committed item")
		{
			p.field(query).set("Ruby");
			REQUIRE(window.trade_view.picker == Picker::base);
			p.shortcut(Shortcut::close);
			CHECK(window.finder_focus() == query);
			CHECK(window.trade_view.draft.base == "Gold Ring");
		}
		SUBCASE("Back abandons a new group and detaches its old field")
		{
			p.action (&Model::add_group)();
			auto retired = p.field(query);
			retired.set("life");
			p.action (&Model::back)();
			retired.set("late edit");
			CHECK(window.finder_focus() == group_button);
			CHECK_FALSE(window.trade_view.adding_group);
		}
		CHECK(window.trade_view.picker == Picker::none);
		CHECK(window.filter_at == Time{});
		CHECK_FALSE(window.trade_view.busy(Interest::catalog));
		CHECK(window.trade_view.draft.groups.size() == 1);
		CHECK(p.model->text(query).empty());
		CHECK(p.model->text(price_min) == "1.50");
		CHECK(p.model->text(price_max) == "-");
		CHECK(p.model->text(market_min) == "2e");
		CHECK(window.errors.contains(price_min));
		CHECK(window.errors.contains(market_min));
		CHECK(window.invalid);
		p.action (&Model::search)();
		CHECK_FALSE(window.trade_view.fetching());
	}

	TEST_CASE("saved stat choices resolve independently of the picker and never cross drafts")
	{
		Trade t;
		trade::Draft input;
		input.groups.push_back({"and", {{"explicit.aspect", {}, "n:1"}}, {}});
		t.reset(input);
		auto first = t.interest(Interest::metadata);
		REQUIRE(first.request);
		auto& metadata = std::get<trade::Catalog>(*first.request);
		REQUIRE(metadata.ids.size() == 1);
		CHECK(metadata.ids.front() == "explicit.aspect");
		t.reset(input);
		t.pick(Picker::stat);
		trade::Reply result;
		result.revision = first.revision;
		result.choices.push_back(
			{"explicit.aspect", "Aspect", "explicit", {}, false, {{"n:1", "First"}, {"n:2", "Second"}}});
		t.deliver(Interest::metadata, result, Clock::now());
		CHECK_FALSE(t.definition("explicit.aspect"));
		result.revision = t.interest(Interest::metadata).revision;
		t.deliver(Interest::metadata, result, Clock::now());
		REQUIRE(t.definition("explicit.aspect"));
		CHECK(t.picker == Picker::stat);
		CHECK(t.busy(Interest::catalog));
		t.pick(Picker::stat_option);
		REQUIRE(t.catalog);
		REQUIRE(t.catalog->choices.size() == 2);
		t.choose(1);
		CHECK(t.draft.groups[0].filters[0].option == "n:2");
	}

	TEST_CASE("a new catalog query retires the old reply immediately")
	{
		Panels p(Workspace{});
		p.shortcut(Shortcut::market);
		p.action(&Model::pick, Picker::stat)();
		auto& t = p.model->front().trade_view;
		auto old = t.interest(Interest::catalog).revision;
		p.field(query).set("strength");
		CHECK_FALSE(t.busy(Interest::catalog));
		CHECK(t.picker == Picker::stat);
		p.model.update(
			[&](Model& m)
			{
				trade::Reply late;
				late.revision = old;
				m.front().trade_view.deliver(Interest::catalog, std::move(late), Clock::now());
				return true;
			});
		CHECK_FALSE(t.catalog);
	}

	TEST_CASE("Evaluate uses the presented league and rail controls and keeps the item when a menu closes")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.front().trade_view;
				t.draft.league = "Standard";
				t.options.push_back({"Standard", "Standard", "league"});
				auto& item = t.item.emplace();
				item.rarity = "Rare";
				item.name = "Storm Circle";
				item.base = "Sapphire Ring";
				item.level = 82;
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 900, 800);
		compute::Executor pool(2);
		ui::Layout frame;
		auto solve = [&]
		{
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {900, 800}, art->fonts, frame);
			frame = test::take(test::run(pool, std::move(graph), layout).second.get());
		};
		solve();
		auto rarity = frame->pick({652, 142}).control;
		REQUIRE(rarity);
		CHECK(rarity->target.handler.role == ui::Role::button);
		auto field = frame->pick({633, 163}).control;
		REQUIRE(field);
		CHECK(field->target.handler.role == ui::Role::editor);
		auto league = frame->pick({410, 46}).control;
		REQUIRE(league);
		REQUIRE(tree.activate(league->target.handler.action, league->visible));
		CHECK(p.model->front().anchor == league->visible);
		CHECK(p.model->front().trade_view.picker == Picker::league);
		solve();
		auto choice = frame->hit({league->visible.x + 15, league->visible.bottom() + 15});
		REQUIRE(choice);
		REQUIRE(tree.activate(*choice));
		CHECK(p.model->front().trade_view.picker == Picker::none);
		CHECK(p.model->front().trade_view.item->name == "Storm Circle");
		solve();
		auto restored = frame->pick({652, 142}).control;
		REQUIRE(restored);
		REQUIRE(tree.activate(restored->target.handler.action, restored->visible));
		CHECK(p.model->front().trade_view.picker == Picker::rarity);
	}

	TEST_CASE("Settings has one draggable title and position both alone and over Evaluate")
	{
		using namespace retinue;
		using Phase = session::Pointer::Phase;
		PlayerDirectory profile;
		Panels p(Workspace::open(profile.root));
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 900);
		ui::Surface surface{{1280, 900}};
		session::Controls controls(p);
		controls.attach(&tree);
		compute::Executor pool(2);
		ui::Time now{};
		auto paint = [&]
		{
			compute::Graph graph;
			auto target = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({1280, 900})),
				test::take(tree.update()), {1280, 900}, art->fonts, {.time = now}));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			controls.presented(surface.input());
		};
		auto drag = [&](ui::Point from, ui::Point to)
		{
			auto& input = surface.input();
			REQUIRE(controls.deliver(input, session::Pointer{Phase::press, from}, {}));
			REQUIRE(controls.deliver(input, session::Pointer{Phase::move, to}, {}));
			REQUIRE(controls.deliver(input, session::Pointer{Phase::release, to}, {}));
			paint();
		};
		auto visible = [&](ui::Point point)
		{
			return bool(surface.accepted()->pick(point).control);
		};
		p.shortcut(Shortcut::hud);
		paint();
		drag({1092, 22}, {190, 122});
		REQUIRE(visible({190, 122}));
		p.shortcut(Shortcut::evaluate);
		paint();
		REQUIRE(visible({459, 46}));
		drag({459, 46}, {730, 124});
		REQUIRE(visible({730, 124}));
		p.shortcut(Shortcut::close);
		paint();
		REQUIRE(p.model->top() == Panel::settings);
		REQUIRE(visible({190, 122}));
		CHECK_FALSE(visible({730, 124}));
		p.shortcut(Shortcut::hud);
		p.shortcut(Shortcut::evaluate);
		paint();
		CHECK_FALSE(visible({190, 122}));
		CHECK(visible({730, 124}));
		p.model.update(
			[](Model& m)
			{
				m.copied("Rarity: Rare\nStorm Circle\nGold Ring");
				m.primary.trade_view.results.emplace().handle = 31;
				return true;
			});
		p.shortcut(Shortcut::hud);
		paint();
		REQUIRE(p.model->settings_visible());
		REQUIRE(visible({190, 122}));
		drag({190, 122}, {250, 160});
		CHECK_FALSE(visible({190, 122}));
		REQUIRE(visible({250, 160}));
		auto close = surface.accepted()->pick({416, 160}).control;
		REQUIRE(close);
		REQUIRE(tree.activate(close->target.handler.action, close->visible));
		paint();
		CHECK_FALSE(p.model->settings_visible());
		CHECK_FALSE(visible({250, 160}));
		CHECK(visible({730, 124}));
		REQUIRE(p.model->primary.trade_view.results);
		CHECK(p.model->primary.trade_view.results->handle == 31);
		p.shortcut(Shortcut::close);
		p.shortcut(Shortcut::hud);
		paint();
		REQUIRE(visible({250, 160}));
		CHECK_FALSE(visible({730, 124}));
		p.banner.set({.mini = Hud::Mini{.rows = {{"Session", "1:05:10"}}}});
		paint();
		now += std::chrono::milliseconds(200);
		paint();
		CHECK_FALSE(visible({640, 40}));
		p.action(&Model::settings_screen, SettingsPage::session)();
		paint();
		REQUIRE(visible({640, 40}));
		drag({640, 40}, {840, 230});
		REQUIRE(visible({840, 230}));
		p.shortcut(Shortcut::hud);
		paint();
		CHECK_FALSE(visible({840, 230}));
		auto& changed = p.model->moved;
		REQUIRE(changed.size() == 3);
		CHECK(changed.at(Panel::settings) != changed.at(Panel::evaluate));
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE_FALSE(p.model->saving);
		Panels reopened(Workspace::open(profile.root));
		auto origin = [&](Panel panel)
		{
			return reopened.position(panel).resolve({0, 0, 1280, 900}, {100, 100}, {0, 0});
		};
		CHECK(origin(Panel::settings) == (ui::Point{150, 146}));
		CHECK(origin(Panel::evaluate) == (ui::Point{630, 110}));
		CHECK(origin(Panel::inspect) == (ui::Point{0, 0}));
		CHECK(origin(Panel::mini) == (ui::Point{732.5, 198}));
		reopened.position(Panel::library).set({410, 26});
		CHECK(origin(Panel::market) == (ui::Point{410, 26}));
	}

	TEST_CASE("gear, F9, scales and New search keep the same Evaluate item and results")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.front().trade_view;
				t.inspect("ring", true, m.files.settings);
				trade::Reply reply;
				reply.revision = t.interest(Interest::item).revision;
				reply.league = "Standard";
				auto& item = reply.item.emplace();
				item.name = "Storm Circle";
				item.base = "Gold Ring";
				item.rarity = "Rare";
				item.category = "accessory.ring";
				item.prediction_available = true;
				item.level = 82;
				t.deliver(Interest::item, std::move(reply), Clock::now());
				t.options = {{"securable", "Instant Buyout", "status", {}, false, {}}};
				t.expanded = true;
				t.results.emplace().handle = 31;
				t.results->listings.resize(18);
				m.front().comparison.set(2);
				return true;
			});
		p.field(level_min, "082");
		auto& m = p.model();
		auto& t = m.front().trade_view;
		REQUIRE(t.busy(Interest::estimate));
		auto estimate = t.interest(Interest::estimate).revision;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 900, 800);
		compute::Executor pool(2);
		ui::Surface surface{{900, 800}};
		auto& input = surface.input();
		session::Controls controls(p);
		controls.attach(&tree);
		auto paint = [&]
		{
			compute::Graph graph;
			auto target = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({900, 800})),
				test::take(tree.update()), {900, 800}, art->fonts));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			controls.presented(input);
		};
		auto click = [&](ui::Point pt, bool redraw = false)
		{
			paint();
			REQUIRE(input.accepted()->pick(pt).control);
			REQUIRE(controls.deliver(input, session::Pointer{session::Pointer::Phase::press, pt}, {}));
			if (redraw) paint();
			REQUIRE(controls.deliver(input, session::Pointer{session::Pointer::Phase::release, pt}, {}));
		};
		click({550, 46});
		REQUIRE(m.settings_visible());
		CHECK(m.settings_page == SettingsPage::evaluate);
		CHECK_FALSE(m.front().comparison());
		CHECK(m.front().panel == Panel::evaluate);
		CHECK_FALSE(t.busy(Interest::search));
		click({694, 86});
		REQUIRE(t.picker == Picker::status);
		CHECK_FALSE(input.accepted()->pick({1, 1}).control);
		click({400, 46});
		CHECK(t.picker == Picker::none);
		REQUIRE(m.settings_visible());
		p.action(&Model::settings_screen, SettingsPage::profiles)();
		p.action (&Model::add_profile)();
		p.field(profile_name).set("Temporary");
		p.model.update(
			[&](Model& state)
			{
				trade::Reply price;
				price.revision = estimate;
				price.prices.emplace_back().value = 7;
				state.front().trade_view.deliver(Interest::estimate, std::move(price), Clock::now());
				return true;
			});
		p.shortcut(Shortcut::close);
		CHECK(m.settings_page == SettingsPage::main);
		CHECK(m.text(profile_name).empty());
		REQUIRE(m.settings_visible());
		click({878, 22});
		CHECK_FALSE(m.settings_visible());
		p.shortcut(Shortcut::hud);
		CHECK(m.settings_visible());
		p.shortcut(Shortcut::close);
		CHECK_FALSE(m.settings_visible());
		CHECK(t.item_name() == "Storm Circle");
		CHECK(m.text(level_min) == "082");
		REQUIRE(t.estimates.size() == 1);
		CHECK(t.estimates.front().value == 7);
		REQUIRE(t.results);
		CHECK(t.results->handle == 31);
		CHECK(t.expanded);
		click({182, 46});
		REQUIRE(m.library_visible());
		CHECK(m.front().panel == Panel::evaluate);
		p.position(Panel::library).set({447, 102});
		click({550, 46});
		REQUIRE(m.library_visible());
		REQUIRE(m.settings_visible());
		CHECK(m.top() == Panel::settings);
		CHECK(t.expanded);
		CHECK(m.text(level_min) == "082");
		CHECK(t.results->handle == 31);
		p.shortcut(Shortcut::close);
		CHECK(m.settings_page == SettingsPage::main);
		p.shortcut(Shortcut::close);
		click({250, 46}, true);
		REQUIRE(m.top() == Panel::evaluate);
		REQUIRE(m.library_visible());
		click({743, 116}, true); // Raise the library by its exposed title.
		REQUIRE(m.top() == Panel::library);
		click({610, 151}); // New search, in the repositioned library.
		REQUIRE_FALSE(m.library_visible());
		REQUIRE(m.primary.panel == Panel::evaluate);
		REQUIRE(m.market.panel == Panel::market);
		REQUIRE(m.foreground == Pane::market);
		p.field(query).set("Gold");
		click({250, 46}); // Exposed Evaluate title, behind the editor.
		REQUIRE(m.foreground == Pane::primary);
		CHECK(m.text(level_min) == "082");
		CHECK(t.expanded);
		REQUIRE(t.results);
		CHECK(t.results->handle == 31);
		click({828, 116}, true); // Raise Market on press; its gear opens Settings on release.
		REQUIRE(m.foreground == Pane::market);
		REQUIRE(m.settings_visible());
		CHECK(m.settings_page == SettingsPage::market);
		p.shortcut(Shortcut::close);
		CHECK(m.settings_page == SettingsPage::main);
		p.shortcut(Shortcut::close);
		REQUIRE_FALSE(m.settings_visible());
		CHECK(m.text(query) == "Gold");
		click({250, 46});
		REQUIRE(m.foreground == Pane::primary);
		// The same gesture works even if there is no repaint between events.
		click({857, 116});
		REQUIRE(m.market.panel == Panel::hidden);
		REQUIRE(m.front().panel == Panel::evaluate);
		CHECK(t.item_name() == "Storm Circle");
		REQUIRE(t.results);
		CHECK(t.results->handle == 31);
		p.shortcut(Shortcut::close);
		CHECK(m.front().panel == Panel::hidden);
	}

	TEST_CASE("Market entry points target the editor without consuming the active item")
	{
		using namespace retinue;
		Model m(Workspace{});
		m.open(Panel::evaluate);
		auto& item = m.primary.trade_view;
		item.item.emplace().base = "Gold Ring";
		item.draft.league = "Standard";
		item.results.emplace().handle = 47;
		m.primary.rows.jump(50, 100);
		m.primary.results.jump(33, 120);
		m.primary.fields.try_emplace(level_min, "082");
		m.shortcut(Shortcut::market);
		REQUIRE(m.library_visible());
		SUBCASE("exchange")
		{
			m.toggle_exchange();
			CHECK(m.market.trade_view.exchange);
		}
		SUBCASE("saved criteria")
		{
			trade::Draft draft;
			draft.base = "Sapphire Ring";
			m.files.market.entries.emplace_back("Sapphire", "", "", draft, std::nullopt);
			m.load_search(0, SearchMode::edit);
			CHECK(m.market.trade_view.draft.base == "Sapphire Ring");
		}
		SUBCASE("link import")
		{
			m.share_links();
			item.imported.emplace().base = "Emerald Ring";
			m.transfer_ready(m.primary);
			CHECK(m.market.trade_view.draft.base == "Emerald Ring");
		}
		REQUIRE(m.foreground == Pane::market);
		REQUIRE(m.market.panel == Panel::market);
		REQUIRE(m.primary.panel == Panel::evaluate);
		REQUIRE(item.results);
		CHECK(item.results->handle == 47);
		CHECK(m.primary.rows() == 50);
		CHECK(m.primary.results() == 33);
		auto& editor = m.market.trade_view;
		editor.results.emplace().handle = 83;
		m.activate(Panel::evaluate);
		REQUIRE(m.foreground == Pane::primary);
		CHECK(m.text(level_min) == "082");
		m.shortcut(Shortcut::close);
		CHECK(m.primary.panel == Panel::hidden);
		REQUIRE(m.front().panel == Panel::market);
		REQUIRE(editor.results);
		CHECK(editor.results->handle == 83);
		m.shortcut(Shortcut::close);
		CHECK(m.front().panel == Panel::hidden);
	}

	TEST_CASE("two trade windows can complete requests in either focus order and replace only one item")
	{
		Model m(Workspace{});
		auto& item = m.primary.trade_view;
		auto& market = m.market.trade_view;
		m.open(Panel::evaluate);
		item.item.emplace().base = "Ruby Ring";
		item.draft.base = "Ruby Ring";
		m.search();
		REQUIRE(item.fetching());
		m.show_market();
		m.new_search();
		market.draft.base = "Gold Ring";
		m.search();
		REQUIRE(market.fetching());
		REQUIRE(item.fetching());
		auto finish = [](Trade& t, unsigned handle)
		{
			trade::Reply result;
			result.revision = t.interest(Interest::search).revision;
			result.handle = handle;
			result.listings.resize(1);
			t.deliver(Interest::search, std::move(result), Clock::now());
		};
		finish(item, 7);
		CHECK(m.foreground == Pane::market);
		CHECK(market.fetching());
		CHECK_FALSE(market.results);
		m.activate(Panel::evaluate);
		finish(market, 9);
		REQUIRE(m.foreground == Pane::primary);
		REQUIRE(item.results);
		CHECK(item.results->handle == 7);
		m.shortcut(Shortcut::inspect);
		CHECK_FALSE(item.results);
		REQUIRE(m.market.panel == Panel::market);
		REQUIRE(market.results);
		CHECK(market.results->handle == 9);
		m.shortcut(Shortcut::close);
		CHECK(m.front().panel == Panel::market);
		CHECK(market.draft.base == "Gold Ring");
		m.copied("Rarity: Rare\nOld item");
		CHECK_FALSE(item.busy(Interest::item));
		CHECK_FALSE(market.busy(Interest::item));
	}

	TEST_CASE("F9, Market and items raise and close independently")
	{
		Model m(Workspace{});
		using enum Panel;
		auto check = [&](std::vector<Panel> order)
		{
			CHECK(m.window_order() == order);
		};
		check({});
		m.shortcut(Shortcut::hud);
		check({settings});
		m.show_market();
		check({settings, library});
		m.new_search();
		check({settings, market});
		m.open(inspect);
		check({settings, market, inspect});
		m.activate(settings);
		check({market, inspect, settings});
		m.shortcut(Shortcut::hud);
		check({market, inspect});
		m.shortcut(Shortcut::hud);
		check({market, inspect, settings});
		m.activate(market);
		check({inspect, settings, market});
		m.shortcut(Shortcut::hud);
		check({inspect, market});
		m.shortcut(Shortcut::hud);
		check({inspect, market, settings});
		m.show_market();
		check({inspect, market, settings, library});
		m.activate(inspect);
		check({market, settings, library, inspect});
		m.shortcut(Shortcut::close);
		check({market, settings, library});
		m.shortcut(Shortcut::close);
		check({market, settings});
		m.shortcut(Shortcut::close);
		check({market});
	}

	TEST_CASE("raising an item cannot redirect a pending Market save")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		m.primary.trade_view.draft.base = "Gold Ring";
		m.open(Panel::market);
		m.market.trade_view.draft.base = "Ruby Ring";
		m.show_market();
		m.save_search();
		m.editors(save_name).try_emplace(save_name, "My filters");
		m.activate(Panel::evaluate);
		m.shortcut(Shortcut::hud);
		m.activate(Panel::library);
		REQUIRE(m.text(save_name) == "My filters");
		m.commit_search();
		REQUIRE(m.pending_library);
		auto& entry = m.pending_library->entries.back();
		CHECK(entry.name == "My filters");
		REQUIRE(entry.draft);
		CHECK(entry.draft->base == "Ruby Ring");
		CHECK(m.settings_visible());
		CHECK(m.primary.trade_view.draft.base == "Gold Ring");
	}

	TEST_CASE("temporary preferences keep the underlying task's editors and scroll positions")
	{
		for (auto panel : {Panel::inspect, Panel::market, Panel::evaluate})
		{
			Model m(Workspace{});
			m.open(panel);
			m.front().trade_view.item.emplace().base = "Gold Ring";
			m.front().fields.try_emplace(price_min, "1.50");
			m.front().rows.jump(75, 200);
			m.front().results.jump(32, 100);
			m.shortcut(Shortcut::hud);
			REQUIRE(m.settings_visible());
			m.settings_screen(SettingsPage::session);
			m.recap_page(RecapPage::areas);
			m.shortcut(Shortcut::hud);
			CHECK_FALSE(m.settings_visible());
			CHECK(m.front().panel == panel);
			CHECK(m.text(price_min) == "1.50");
			CHECK(m.front().rows() == 75);
			CHECK(m.front().results() == 32);
			CHECK(m.front().trade_view.item->base == "Gold Ring");
		}
	}

	TEST_CASE("result filters refresh in place and a modifier edit collapses the table")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		auto& t = m.front().trade_view;
		t.expanded = true;
		t.item.emplace().level = 82;
		t.results.emplace().total = 17;
		t.options.push_back({"online", "Online", "status"});
		m.pick(Picker::status);
		m.choose(0);
		REQUIRE(t.results);
		CHECK(t.results->total == 17);
		CHECK(t.fetching());
		CHECK(t.expanded);
		CHECK(t.draft.status == "online");
		m.toggle_level();
		CHECK_FALSE(t.expanded);
		CHECK_FALSE(t.fetching());
	}

	TEST_CASE("Editing survives repaints and the first Search click submits the edited bound")
	{
		using namespace retinue;
		using session::Key;
		using session::Pointer;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (auto key : {level_min, level_max, price_min})
		{
			CAPTURE(key);
			auto panel = key == price_min ? Panel::market : Panel::evaluate;
			bool maximum = key == level_max;
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.open(panel);
					if (panel == Panel::evaluate)
					{
						auto& item = m.front().trade_view.item.emplace();
						item.base = "Gold Ring";
						item.rarity = "Rare";
						item.level = 82;
					}
					return true;
				});
			auto tree = overlay(p, art, 900, 800);
			ui::Surface surface{{900, 800}};
			auto& input = surface.input();
			session::Controls controls(p);
			controls.attach(&tree);
			auto paint = [&]
			{
				compute::Graph graph;
				auto target = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({900, 800})),
					test::take(tree.update()), {900, 800}, art->fonts));
				auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
				REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
				controls.presented(input);
			};
			paint();
			if (panel == Panel::market)
			{
				REQUIRE(controls.editor());
				CHECK(p.model->market.finder_focus() == query);
			}
			auto first = input.accepted()->tab({}, false);
			auto field = first;
			while (field && !field->field)
			{
				field = input.accepted()->tab(field->target, false);
				REQUIRE((!field || field->target != first->target));
			}
			REQUIRE(field);
			auto finder = field;
			if (panel == Panel::market || maximum)
			{
				field = input.accepted()->tab(finder->target, false);
				REQUIRE(field);
				REQUIRE(field->field);
			}
			auto box = field->visible;
			ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
			REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, point}, {}));
			REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, point}, {}));
			REQUIRE(controls.editor());
			REQUIRE(controls.deliver(input, session::KeyboardFocus{true}, {}));
			REQUIRE(controls.deliver(input, Key{Key::Code::select_all, 0, {}, true, false, true}, {}));
			// The initial lower bound for a level 82 item is 82.
			for (auto digit : {maximum ? "9" : "3", "8"})
			{
				REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, digit, true}, {}));
				paint();
				REQUIRE(controls.editor());
				REQUIRE(input.focus());
				CHECK(input.focus()->target == field->target);
			}
			REQUIRE(controls.editor()->text() == (maximum ? "98" : "38"));
			REQUIRE_FALSE(p.model->front().invalid);
			auto& draft = p.model->front().trade_view.draft;
			if (panel == Panel::evaluate)
			{
				auto& t = p.model->primary.trade_view;
				REQUIRE_FALSE(t.busy(Interest::search));
				auto search = input.accepted()->tab({}, true);
				REQUIRE(search);
				REQUIRE(search->visible.width == 400);
				ui::Point point{search->visible.x + 200, search->visible.y + 20};
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::move, point}, {}));
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, point}, {}));
				CHECK_FALSE(controls.needs_keyboard(input));
				REQUIRE(controls.deliver(input, session::KeyboardFocus{false, true}, {}));
				paint();
				REQUIRE(input.pressed());
				REQUIRE_FALSE(t.busy(Interest::search));
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, point}, {}));
				auto& pending = t.interest(Interest::search);
				REQUIRE(pending.request);
				auto& submitted = std::get<trade::Search>(*pending.request).draft;
				CHECK((maximum ? submitted.level.max : submitted.level.min) == (maximum ? 98 : 38));
				auto revision = pending.revision;
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, point}, {}));
				CHECK(pending.revision == revision);
			}
			else
			{
				CHECK(draft.price.min == 38);
				auto rect = finder->visible;
				ui::Point search{rect.x + rect.width / 2, rect.y + rect.height / 2};
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, search}, {}));
				REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, search}, {}));
				REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, "Ring", true}, {}));
				paint();
				REQUIRE(p.model->front().trade_view.picker == Picker::base);
				REQUIRE(controls.editor());
				CHECK(controls.editor()->text() == "Ring");
				auto editor = *controls.editor();
				auto caret = editor.selection();
				REQUIRE(controls.deliver(input, Key{Key::Code::down, 0, {}, true}, {}));
				REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
				CHECK_FALSE(p.model->market.current_suggestion());
				CHECK_FALSE(p.model->market.trade_view.fetching());
				p.model.update(
					[](Model& m)
					{
						auto& t = m.front().trade_view;
						m.front().filter_at = {};
						t.pick(Picker::base, m.text(query));
						trade::Reply result;
						result.revision = t.interest(Interest::catalog).revision;
						for (unsigned i = 0; i < 10; ++i)
							result.choices.push_back(
								{"Ring " + std::to_string(i), "", "accessory.ring", {}, false, {}});
						t.deliver(Interest::catalog, std::move(result), Clock::now());
						return true;
					});
				paint();
				REQUIRE(controls.editor());
				REQUIRE(p.model->market.finder_focus() == query);
				REQUIRE(input.focus());
				auto first_match = input.accepted()->tab(input.focus()->target, false);
				REQUIRE(first_match);
				auto list = input.accepted()->locate(first_match->target).scroll;
				REQUIRE(list);
				REQUIRE(list->maximum > 0);
				REQUIRE(controls.deliver(input, session::Compose{.preedit = "i", .destination = editor}, {}));
				REQUIRE(controls.deliver(input, Key{Key::Code::down, 0, {}, true}, {}));
				REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
				REQUIRE(controls.deliver(input, Key{Key::Code::escape, 0, {}, true}, {}));
				CHECK_FALSE(editor.composing());
				CHECK(p.model->market.trade_view.picker == Picker::base);
				for (auto code : {Key::Code::down, Key::Code::enter})
				{
					REQUIRE(controls.deliver(input, Key{.code = code, .pressed = true, .shift = true}, {}));
					REQUIRE(controls.deliver(input, Key{.code = code, .pressed = true, .control = true}, {}));
					REQUIRE(controls.deliver(input, Key{.code = code, .pressed = true, .alt = true}, {}));
				}
				CHECK(p.model->market.current_suggestion() == 0);
				REQUIRE(controls.deliver(input, Key{Key::Code::up, 0, {}, true}, {}));
				CHECK(p.model->front().suggestion == 0);
				for (int n = 0; n < 12; ++n)
					REQUIRE(
						controls.deliver(input, Key{.code = Key::Code::down, .pressed = true, .repeat = n > 0}, {}));
				CHECK(p.model->front().suggestion == 9);
				// Accept the reveal request, then the placement with its corrected offset.
				paint();
				paint();
				auto viewport = list->viewport;
				auto last = input.accepted()->pick({viewport.x + 10, viewport.bottom() - 1});
				REQUIRE(last.control);
				REQUIRE(last.scroll);
				CHECK(last.scroll->offset == last.scroll->maximum);
				CHECK(last.control->target.handler.role == ui::Role::button);
				CHECK(last.control->visible.height == first_match->visible.height);
				CHECK_FALSE(input.accepted()->locate(first_match->target).control);
				REQUIRE(controls.editor() == editor);
				CHECK(editor.selection() == caret);
				REQUIRE(controls.deliver(input, Key{.code = Key::Code::enter, .pressed = true, .repeat = true}, {}));
				CHECK(draft.base.empty());
				REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
				CHECK(draft.base == "Ring 9");
				CHECK(draft.price.min == 38);
				CHECK_FALSE(p.model->front().trade_view.fetching());
				paint();
				REQUIRE(controls.editor());
				CHECK(p.model->market.finder_focus() == price_max);
				REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, "50", true}, {}));
				CHECK(draft.price.max == 50);
			}
			REQUIRE(controls.deliver(input, session::KeyboardFocus{false}, {}));
			CHECK_FALSE(controls.needs_keyboard(input));
		}
	}

	TEST_CASE("Market finder pages keep the query editor through movement, replacement and toggles")
	{
		using namespace retinue;
		using session::Key;
		using enum Key::Code;
		Panels p(Workspace{});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 900, 640);
		compute::Executor pool(2);
		ui::Surface surface{{900, 640}};
		auto& input = surface.input();
		session::Controls controls(p);
		controls.attach(&tree);
		auto paint = [&]
		{
			compute::Graph graph;
			auto task = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({900, 640})),
				test::take(tree.update()), {900, 640}, art->fonts));
			auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			controls.presented(input);
		};
		auto press = [&](Key::Code code, bool repeat = false)
		{
			REQUIRE(controls.deliver(input, Key{.code = code, .pressed = true, .repeat = repeat}, {}));
		};
		auto publish = [&](std::vector<trade::Choice> choices, std::optional<unsigned> next = {})
		{
			p.model.update(
				[&](Model& m)
				{
					auto& t = m.market.trade_view;
					if (m.market.filter_at != Time{})
					{
						m.market.filter_at = {};
						t.pick(t.picker, m.text(query));
					}
					trade::Reply result;
					result.revision = t.interest(Interest::catalog).revision;
					result.choices = std::move(choices);
					result.next = next;
					t.deliver(Interest::catalog, std::move(result), Clock::now());
					return true;
				});
			paint();
		};
		auto& window = p.model->market;
		auto& t = window.trade_view;
		SUBCASE("stat rejection keeps the query; a numeric match reveals its own minimum")
		{
			p.model.update(
				[](Model& m)
				{
					m.open(Panel::market);
					auto& draft = m.market.trade_view.draft;
					draft.base = "Gold Ring";
					auto& group = draft.groups.emplace_back();
					for (unsigned i = 0; i < 16; ++i)
						group.filters.push_back({"explicit.life" + std::to_string(i), {}, {}, false});
					return true;
				});
			p.field(price_max).set("-");
			p.action(&Model::pick, Picker::stat)();
			paint();
			REQUIRE(controls.editor());
			CHECK(window.finder_focus() == query);
			auto editor = *controls.editor();
			REQUIRE(controls.deliver(input, Key{other, 0, "life", true}, {}));
			publish({{"explicit.life0", "Life", "explicit", {}, true, {}},
				{"explicit.life16", "More life", "explicit", {}, true, {}}});
			press(home);
			CHECK(editor.selection().cursor == 0);
			press(end);
			CHECK(editor.selection().cursor == 4);
			press(enter);
			paint();
			REQUIRE(t.picker == Picker::stat);
			CHECK(t.message == "Already in this group");
			CHECK(p.model->text(query) == "life");
			CHECK(controls.editor() == editor);
			press(down);
			press(enter);
			REQUIRE(t.picker == Picker::none);
			paint();
			paint();
			REQUIRE(input.focus());
			REQUIRE(controls.editor());
			CHECK(window.finder_focus() == market_min + 32);
			REQUIRE(controls.deliver(input, Key{other, 0, "42", true}, {}));
			auto& filters = t.draft.groups.front().filters;
			REQUIRE(filters.size() == 17);
			CHECK(filters.back().id == "explicit.life16");
			CHECK(filters.back().bounds.min == 42);
			CHECK(p.model->text(price_max) == "-");
			CHECK(window.invalid);
		}
		SUBCASE("More replaces the page without retargeting a retired row")
		{
			p.shortcut(Shortcut::market);
			p.action(&Model::pick, Picker::stat)();
			paint();
			REQUIRE(controls.editor());
			auto editor = *controls.editor();
			REQUIRE(controls.deliver(input, Key{other, 0, "mana", true}, {}));
			std::vector<trade::Choice> rows;
			for (unsigned i = 0; i < 30; ++i)
				rows.push_back({"explicit.mana" + std::to_string(i), "Mana", "explicit", {}, true, {}});
			publish(std::move(rows), 30);
			REQUIRE(t.catalog);
			auto stale = p.action(&Model::choose_row, t.catalog->revision, 0u);
			for (unsigned i = 0; i < 30; ++i) press(down, i > 0);
			paint();
			paint();
			REQUIRE(controls.editor() == editor);
			CHECK(window.current_suggestion() == 30);
			auto more = input.accepted()->tab({}, true);
			REQUIRE(more);
			CHECK(more->target.handler.role == ui::Role::button);
			CHECK(more->visible.width == 392);
			CHECK(more->visible.height == 24);
			auto list = input.accepted()->locate(more->target).scroll;
			REQUIRE(list);
			CHECK(list->offset > 0);
			CHECK(more->visible.bottom() <= list->viewport.bottom());
			press(enter);
			REQUIRE(t.busy(Interest::catalog));
			auto& request = std::get<trade::Catalog>(*t.interest(Interest::catalog).request);
			CHECK(request.offset == 30);
			CHECK(request.contains == "mana");
			press(enter);
			publish({{"explicit.new", "Mana", "explicit", {}, true, {}}});
			stale();
			CHECK(t.draft.groups.empty());
			CHECK(window.current_suggestion() == 0);
			CHECK(controls.editor() == editor);
			REQUIRE(controls.deliver(input, Key{other, 0, "x", true}, {}));
			press(enter);
			publish({});
			press(down);
			press(enter);
			CHECK_FALSE(window.current_suggestion());
			CHECK(t.draft.groups.empty());
			CHECK(t.picker == Picker::stat);
		}
		SUBCASE("raising a peer retires keyboard ownership before the next presentation")
		{
			p.model.update(
				[](Model& m)
				{
					m.open(Panel::evaluate);
					m.primary.trade_view.item.emplace().base = "Ruby Ring";
					m.primary.trade_view.draft.base = "Ruby Ring";
					m.new_search();
					m.market.trade_view.draft.base = "Gold Ring";
					m.pick(Picker::stat);
					return true;
				});
			publish({{"explicit.life", "Life"}, {"explicit.mana", "Mana"}});
			REQUIRE(controls.editor());
			p.action(&Model::activate, Panel::evaluate)();
			press(down);
			press(enter);
			CHECK_FALSE(p.model->primary.trade_view.fetching());
			CHECK(window.current_suggestion() == 0);
			CHECK(t.draft.groups.empty());
			paint();
			CHECK_FALSE(controls.editor());
			press(escape);
			paint();
			CHECK(p.model->top() == Panel::market);
			CHECK(t.picker == Picker::stat);
			press(escape);
			paint();
			REQUIRE(input.focus());
			CHECK(window.finder_focus() == stat_button);
			CHECK(t.picker == Picker::none);
			press(enter);
			paint();
			CHECK(t.picker == Picker::stat);
			REQUIRE(controls.editor());
		}
		SUBCASE("Have and Want skip the opposite side and return to the opener")
		{
			p.action (&Model::toggle_exchange)();
			p.field(price_min).set("0");
			p.model.update(
				[](Model& m)
				{
					m.market.trade_view.draft.have.push_back("chaos");
					m.pick(Picker::want);
					return true;
				});
			paint();
			REQUIRE(controls.editor());
			auto editor = *controls.editor();
			REQUIRE(controls.deliver(input, Key{other, 0, "orb", true}, {}));
			publish({{"exalted", "Exalted Orb"}, {"divine", "Divine Orb"}, {"chaos", "Chaos Orb"},
				{"chance", "Orb of Chance"}});
			CHECK(window.current_suggestion() == 1);
			press(up);
			press(enter);
			press(enter, true);
			press(down);
			CHECK(window.current_suggestion() == 3);
			press(enter);
			paint();
			REQUIRE(controls.editor() == editor);
			CHECK(editor.text() == "orb");
			CHECK(t.draft.want == std::vector<std::string>{"divine", "chance"});
			press(up, true);
			CHECK(window.current_suggestion() == 1);
			press(enter);
			CHECK(t.draft.want == std::vector<std::string>{"chance"});
			press(escape);
			paint();
			REQUIRE(input.focus());
			CHECK_FALSE(controls.editor());
			CHECK(window.finder_focus() == want_button);
			press(enter);
			REQUIRE(t.picker == Picker::want);
			paint();
			REQUIRE(controls.editor());
			CHECK(controls.editor()->text().empty());
			press(escape);
			p.action(&Model::pick, Picker::have)();
			publish({{"chance", "Orb of Chance"}});
			REQUIRE(controls.editor());
			press(down);
			press(enter);
			CHECK_FALSE(window.current_suggestion());
			CHECK(t.draft.have == std::vector<std::string>{"exalted", "chaos"});
			REQUIRE(controls.deliver(input, Key{other, 0, "orb", true}, {}));
			publish({{"chance", "Orb of Chance"}, {"divine", "Divine Orb"}});
			press(enter);
			CHECK(t.draft.have == std::vector<std::string>{"exalted", "chaos", "divine"});
			CHECK(t.picker == Picker::have);
			press(escape);
			paint();
			REQUIRE(input.focus());
			CHECK(window.finder_focus() == have_button);
			CHECK(p.model->text(price_min) == "0");
			CHECK(window.invalid);
		}
		CHECK_FALSE(t.fetching());
	}

	TEST_CASE("Evaluate stock edits affect requested units, never the copied stack or the unit quote")
	{
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.front().trade_view;
				t.inspect("Divine Orb", true, m.files.settings);
				trade::Reply reply;
				reply.revision = t.interest(Interest::item).revision;
				auto& item = reply.item.emplace();
				item.instrument = "divine";
				auto& stack = item.modifiers.emplace_back();
				stack.id = "property.stock";
				stack.value = 5;
				t.deliver(Interest::item, std::move(reply), Clock::now());
				t.prices.emplace_back().value = 48;
				return true;
			});
		auto& t = p.model->front().trade_view;
		CHECK(t.exchange);
		REQUIRE(t.draft.stock.min == 5.);
		auto lower = p.field(price_min, "5");
		lower.set("3");
		CHECK(t.draft.stock.min == 3.);
		CHECK_FALSE(t.draft.price.min);
		CHECK(t.item->modifiers.front().value == 5.);
		REQUIRE_FALSE(t.prices.empty());
		CHECK(t.prices.front().value == 48);
		for (auto bad : {"0", "3.1", "-1", "1000000001"})
		{
			lower.set(bad);
			CHECK(p.model->front().invalid);
			CHECK(t.draft.stock.min == 3.);
		}
		lower.set("1");
		CHECK_FALSE(p.model->front().invalid);
	}

	TEST_CASE("Evaluate ranges track property rows, not modifier storage order")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& item = m.front().trade_view.item.emplace();
				item.rarity = "Rare";
				item.base = "Runeforged Explorer Armour";
				auto add = [&](std::string id, double value)
				{
					auto& row = item.modifiers.emplace_back();
					row.id = id;
					row.text = id;
					row.section = "property";
					row.resolution = "resolved";
					row.all_mods.min = value;
				};
				add("property.ar", 362);
				add("property.str", 31);
				add("property.quality", 20);
				item.requirements = {{"31 Str", {{0, 2, 0}}, 1}};
				item.properties = {{"Quality: +20%", {{9, 13, 1}}, 2}, {"Armour: 362", {{8, 11, 1}}, 0}};
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1200, 900);
		compute::Executor pool(2);
		compute::Graph graph;
		auto layout = ui::arrange(graph, test::take(tree.update()), {1200, 900}, art->fonts, {});
		auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
		auto first = frame->tab({}, false);
		auto field = first;
		std::vector<std::string> ranges;
		REQUIRE(first);
		do
		{
			if (field->field)
			{
				auto editor = tree.editor(field->target.handler.action);
				REQUIRE(editor);
				ranges.emplace_back(editor->text());
				if (ranges.back() == "362")
				{
					auto& box = field->visible;
					auto label = frame->pick({frame->ink->bounds().x + 212, box.y + box.height / 2}).control;
					REQUIRE(label);
					REQUIRE(tree.activate(label->target.handler.action));
					auto& groups = p.model->front().trade_view.draft.groups;
					REQUIRE(groups.size() == 1);
					REQUIRE(groups.front().filters.size() == 1);
					CHECK(groups.front().filters.front().id == "property.ar");
				}
			}
			field = frame->tab(field->target, false);
		} while (field && field->target != first->target);
		CHECK(ranges == std::vector<std::string>{"31", "", "20", "", "362", ""});
	}

	TEST_CASE("missed item shortcuts retire the read, not the peer or a newer request")
	{
		using namespace std::chrono_literals;
		auto now = Clock::now();
		Panels p(Workspace{});
		retinue::compute::Executor pool(2);
		p.shortcut(Shortcut::evaluate);
		p.model.update(
			[&](Model& m)
			{
				m.copied({}, now);
				return true;
			});
		REQUIRE(p.model->feedback);
		CHECK(p.model->feedback->message.starts_with("Hover an item"));
		CHECK(p.model->front().panel == Panel::hidden);
		CHECK_FALSE(p.model->primary.trade_view.busy(Interest::item));
		p.advance(pool, now + 1999ms);
		REQUIRE(p.model->feedback);
		p.advance(pool, now + 2s);
		CHECK_FALSE(p.model->feedback);

		Model m(Workspace{});
		m.open(Panel::market);
		m.market.trade_view.draft.base = "Gold Ring";
		m.shortcut(Shortcut::inspect);
		m.copied("Unexpected clipboard contents", now);
		REQUIRE(m.feedback);
		CHECK(m.feedback->message.contains("not recognized"));
		CHECK(m.front().panel == Panel::market);
		CHECK(m.front().trade_view.draft.base == "Gold Ring");
		m.shortcut(Shortcut::evaluate);
		CHECK_FALSE(m.feedback);
		m.copied("Rarity: Rare\nBad", now);
		auto& t = m.primary.trade_view;
		trade::Reply reply;
		reply.revision = t.interest(Interest::item).revision;
		reply.status = "invalid_item";
		m.shortcut(Shortcut::inspect);
		m.copied("Rarity: Rare\nNew", now);
		t.deliver(Interest::item, reply, now);
		m.item_response(now);
		CHECK_FALSE(m.feedback);
		REQUIRE(t.busy(Interest::item));
		m.activate(Panel::market);
		reply.revision = t.interest(Interest::item).revision;
		t.deliver(Interest::item, reply, now);
		m.item_response(now);
		CHECK(m.primary.panel == Panel::hidden);
		CHECK(m.front().panel == Panel::market);
		CHECK(m.front().trade_view.draft.base == "Gold Ring");
		REQUIRE(m.feedback);
		CHECK(m.feedback->message.contains("not recognized"));
	}

	TEST_CASE("losing game focus cancels only a pending item, never a peer or an accepted item")
	{
		Panels p(Workspace{});
		p.shortcut(Shortcut::market);
		p.shortcut(Shortcut::evaluate);
		REQUIRE(p.model->copying);
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::session)();
		p.suspend();
		CHECK_FALSE(p.model->copying);
		CHECK(p.model->primary.panel == Panel::hidden);
		CHECK(p.model->market.panel == Panel::market);
		CHECK(p.model->top() == Panel::settings);
		CHECK(p.model->settings_page == SettingsPage::session);
		CHECK_FALSE(p.model->feedback);
		p.shortcut(Shortcut::evaluate);
		p.model.update(
			[](Model& m)
			{
				m.copied("Rarity: Rare\nNew");
				return true;
			});
		p.action(&Model::open, Panel::settings)();
		p.suspend();
		CHECK(p.model->top() == Panel::settings);
		CHECK(p.model->settings_page == SettingsPage::session);
		CHECK(p.model->primary.panel == Panel::evaluate);
		CHECK(p.model->primary.trade_view.busy(Interest::item));
	}

	TEST_CASE("late copy rejection keeps the current settings draft; service errors remain on the item")
	{
		auto now = Clock::now();
		Model m(Workspace{});
		m.shortcut(Shortcut::inspect);
		m.copied("Rarity: Rare\nBad");
		m.shortcut(Shortcut::hud);
		m.settings_screen(SettingsPage::warnings);
		m.clear_warnings();
		auto& t = m.primary.trade_view;
		trade::Reply reply;
		reply.revision = t.interest(Interest::item).revision;
		reply.status = "invalid_item";
		t.deliver(Interest::item, reply, now);
		m.item_response(now);
		REQUIRE(m.top() == Panel::settings);
		REQUIRE(m.preferences.warnings);
		CHECK_FALSE(m.preferences.warnings->rows.front().enabled);
		m.shortcut(Shortcut::evaluate);
		m.copied("Rarity: Rare\nNew");
		reply.revision = t.interest(Interest::item).revision;
		reply.status = "catalog_unavailable";
		t.deliver(Interest::item, reply, now);
		m.item_response(now);
		CHECK(m.front().panel == Panel::evaluate);
		CHECK(t.message == "catalog_unavailable");
		CHECK_FALSE(m.feedback);
	}

	TEST_CASE("Waystone preferences preserve custom thresholds until Save and cancel without publishing")
	{
		Model m(Workspace{});
		auto& rules = m.files.settings.warnings;
		rules.clear();
		rules[hazards[0].id].maximum = 12;
		rules["OtherFamily"].minimum = 19;
		m.open(Panel::settings);
		m.settings_screen(SettingsPage::warnings);
		auto& draft = *m.preferences.warnings;
		REQUIRE(draft.rows.size() == hazards.size() + 1);
		m.suggested_warnings();
		CHECK(draft.rows[0].limit.maximum == 12);
		CHECK(draft.rows[1].enabled);
		CHECK(draft.rows.back().enabled);
		CHECK(draft.rows.back().family == "OtherFamily");
		m.clear_warnings();
		CHECK_FALSE(draft.rows.back().enabled);
		m.warning_group(hazard_groups.size());
		m.toggle_warning(hazards.size());
		CHECK(draft.rows.back().enabled);
		CHECK(draft.rows.back().limit.minimum == 19);
		m.edit_warning("OtherFamily");
		m.preferences.fields.try_emplace(warning_value, "invalid");
		m.set_warning(Threshold::maximum);
		CHECK_FALSE(m.status.empty());
		CHECK(draft.rows.back().limit.minimum == 19);
		m.shortcut(Shortcut::close);
		CHECK(m.settings_page == SettingsPage::warnings);
		m.shortcut(Shortcut::close);
		CHECK(m.settings_page == SettingsPage::main);
		CHECK_FALSE(m.preferences.warnings);
		CHECK_FALSE(m.save);
		CHECK(rules.size() == 2);
		CHECK(rules.at("OtherFamily").minimum == 19);
		CHECK(rules.at(hazards[0].id).maximum == 12);
	}

	TEST_CASE("Waystone warnings publish together after a successful write and retain the draft on conflict")
	{
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto workspace = Workspace::open(profile.root);
		workspace.settings.warnings.clear();
		workspace.settings.warnings["OtherFamily"].minimum = 23;
		REQUIRE(workspace.save(Document::settings));
		Panels p(std::move(workspace));
		p.action(&Model::open, Panel::settings)();
		p.action(&Model::settings_screen, SettingsPage::warnings)();
		p.action (&Model::suggested_warnings)();
		p.action(&Model::edit_warning, std::string(hazards[1].id))();
		p.field(warning_value).set("17.5");
		p.action(&Model::set_warning, Threshold::maximum)();
		p.action (&Model::save_warnings)();
		REQUIRE(p.model->preferences.committing);
		CHECK(p.model->files.settings.warnings.size() == 1);
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE(p.model->settings_page == SettingsPage::main);
		auto other = Workspace::open(profile.root);
		CHECK(other.settings.warnings == p.model->files.settings.warnings);
		CHECK(other.settings.warnings.at(hazards[1].id).maximum == 17.5);
		CHECK(other.settings.warnings.at("OtherFamily").minimum == 23);
		p.action(&Model::settings_screen, SettingsPage::warnings)();
		p.action (&Model::clear_warnings)();
		other.settings.corner = !other.settings.corner;
		REQUIRE(other.save(Document::settings));
		p.action (&Model::save_warnings)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE(p.model->preferences.warnings);
		CHECK_FALSE(p.model->preferences.committing);
		CHECK_FALSE(p.model->preferences.warnings->rows.back().enabled);
		CHECK_FALSE(p.model->status.empty());
		CHECK(p.model->files.settings.warnings == other.settings.warnings);
		CHECK(Workspace::open(profile.root).settings.corner == other.settings.corner);
	}

	TEST_CASE("Evaluate offers variant cards instead of range inputs and Inspect edits a warning from its line")
	{
		using namespace retinue;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (auto panel : {Panel::evaluate, Panel::inspect})
		{
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.open(panel);
					auto& item = m.front().trade_view.item.emplace();
					item.level = 82;
					if (panel == Panel::evaluate)
					{
						item.base = "Gold Ring";
						item.rarity = "Unique";
						item.variants = {"Andvarius", "Perandus Seal", "Ventor's Gamble"};
					}
					else
					{
						item.item_class = "Waystones";
						item.base = "Waystone (Tier 14)";
						item.rarity = "Rare";
						item.ranking = "ready";
						auto& mod = item.modifiers.emplace_back();
						mod.text = "20(20-24)% increased Monster Damage";
						mod.warning = "MapMonsterDamageIncrease";
						mod.warning_roll = 20;
					}
					return true;
				});
			auto tree = overlay(p, art, 1200, 900);
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {1200, 900}, art->fonts, {});
			auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
			CHECK(p.model->front().fields.empty());
			auto x = frame->ink->bounds().x + 212;
			bool activated = false;
			for (int y = 74; y < 500; ++y)
			{
				auto hit = frame->pick({x, double(y)});
				if (!hit.anchor || !hit.control || hit.control->target.handler.role != ui::Role::button) continue;
				REQUIRE(tree.activate(hit.control->target.handler.action));
				activated = true;
				break;
			}
			REQUIRE(activated);
			if (panel == Panel::evaluate)
			{
				CHECK(p.model->front().trade_view.item_name() == "Perandus Seal");
				CHECK(p.model->front().trade_view.busy(Interest::search));
			}
			else
			{
				REQUIRE(p.model->inspection);
				CHECK(p.model->inspection->family == "MapMonsterDamageIncrease");
				CHECK(p.model->inspection->row == 0);
				p.field(inspect_value).set("23");
				p.shortcut(Shortcut::hud);
				p.action(&Model::settings_screen, SettingsPage::warnings)();
				p.action(&Model::edit_warning, std::string{"MapMonsterDamageIncrease"})();
				p.field(warning_value).set("34");
				p.action(&Model::activate, Panel::inspect)();
				CHECK(p.model->text(inspect_value) == "23");
				p.shortcut(Shortcut::close);
				CHECK_FALSE(p.model->inspection);
				CHECK(p.model->text(warning_value) == "34");
				CHECK(p.model->preferences.family == "MapMonsterDamageIncrease");
				CHECK(p.model->front().panel == Panel::inspect);
				CHECK_FALSE(p.model->front().trade_view.busy(Interest::search));
				p.shortcut(Shortcut::hud);
				p.action(&Model::inspect_warning, 0u)();
				p.action(&Model::set_warning, Threshold::any)();
				REQUIRE(p.model->pending_settings);
				CHECK(p.model->pending_settings->warnings.contains("MapMonsterDamageIncrease"));
				CHECK_FALSE(p.model->preferences.warnings);
			}
		}
	}

	TEST_CASE("Evaluate reserves price geometry while loading and retires each pulse on completion")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (auto kind : {"range", "amount", "currency"})
		{
			bool exchange = std::string_view(kind) == "currency";
			auto interest = exchange ? Interest::prices : Interest::estimate;
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.open(Panel::evaluate);
					auto& t = m.front().trade_view;
					t.inspect("item", true, {});
					trade::Reply reply;
					reply.revision = t.interest(Interest::item).revision;
					auto& item = reply.item.emplace();
					item.rarity = exchange ? "Currency" : "Rare";
					item.base = exchange ? "Divine Orb" : "Gold Ring";
					if (exchange) item.instrument = "divine";
					item.prediction_available = !exchange;
					t.deliver(Interest::item, std::move(reply), Clock::now());
					return true;
				});
			auto tree = overlay(p, art, 900, 800);
			auto draw = [&](std::chrono::milliseconds time, bool reduced = false)
			{
				compute::Graph graph;
				auto layout =
					ui::arrange(graph, test::take(tree.update(ui::Time{} + time, reduced)), {900, 800}, art->fonts, {});
				auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
				return frame->ink->bounds().bottom();
			};
			REQUIRE(p.model->front().trade_view.busy(interest));
			auto pending = draw(0ms, true);
			CHECK_FALSE(tree.deadline());
			CHECK(draw(1ms) == pending);
			REQUIRE(tree.deadline());
			CHECK(*tree.deadline() == ui::Time{} + 534ms);
			CHECK(draw(2ms, true) == pending);
			CHECK_FALSE(tree.deadline());
			CHECK(draw(3ms) == pending);
			CHECK(draw(1500ms) == pending);
			REQUIRE(tree.deadline());
			CHECK(*tree.deadline() <= ui::Time{} + 1533ms);
			p.model.update(
				[&](Model& m)
				{
					auto& t = m.front().trade_view;
					trade::Reply reply;
					reply.revision = t.interest(interest).revision;
					auto& price = reply.prices.emplace_back();
					price.value = 37;
					price.currency = "exalted";
					if (std::string_view(kind) == "range")
					{
						price.low = 32;
						price.high = 48;
						price.confidence = 75;
					}
					t.deliver(interest, std::move(reply), Clock::now());
					return true;
				});
			CHECK(draw(1600ms) == pending);
			CHECK_FALSE(tree.deadline());
			if (exchange) continue;
			p.model.update(
				[](Model& m)
				{
					m.toggle_estimate();
					return true;
				});
			CHECK(draw(1700ms) == pending);
			CHECK(tree.animating());
			CHECK(draw(1750ms) > pending);
			REQUIRE(tree.deadline());
			p.model.update(
				[](Model& m)
				{
					auto& t = m.front().trade_view;
					trade::Reply reply;
					reply.revision = t.interest(Interest::factors).revision;
					reply.status = "unavailable";
					t.deliver(Interest::factors, std::move(reply), Clock::now());
					return true;
				});
			CHECK(draw(1800ms) > pending);
			CHECK_FALSE(tree.deadline());
			CHECK(draw(2100ms) > pending);
			CHECK_FALSE(tree.animating());
		}
	}

	TEST_CASE("Estimate disclosure remains mounted and interactive above expanded results")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.front().trade_view;
				auto& item = t.item.emplace();
				item.rarity = "Rare";
				item.base = "Gold Ring";
				item.ranking = "unavailable";
				auto& mod = item.modifiers.emplace_back();
				mod.section = "explicit";
				mod.text = "Unmatched modifier";
				mod.resolution = "ambiguous";
				auto& quote = t.estimates.emplace_back();
				quote.currency = "exalted";
				quote.value = 40;
				quote.low = 30;
				quote.high = 50;
				quote.confidence = 75;
				t.expanded = true;
				t.results.emplace().listings.emplace_back().account = "Example";
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1200, 900);
		compute::Executor pool(2);
		compute::Graph graph;
		auto layout = ui::arrange(graph, test::take(tree.update()), {1200, 900}, art->fonts, {});
		auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
		auto x = frame->ink->bounds().x + 212;
		bool modifier_hint = false, profile_hints = false;
		for (int y = 0; y < 900; ++y)
		{
			auto hit = frame->pick({x, double(y)});
			if (hit.scroll && hit.anchor)
			{
				if (hit.control) CHECK(hit.control->target.handler.role != ui::Role::button);
				modifier_hint = true;
			}
			if (!profile_hints)
			{
				auto quick = frame->pick({x - 45, double(y)});
				auto broad = frame->pick({x + 45, double(y)});
				profile_hints = quick.anchor && broad.anchor && quick.control && broad.control &&
				                quick.control->target.handler.role == ui::Role::button &&
				                broad.control->target.handler.role == ui::Role::button &&
				                quick.control->target != broad.control->target;
				continue;
			}
			if (!hit.anchor || !hit.control || hit.control->target.handler.role != ui::Role::button) continue;
			REQUIRE(tree.activate(hit.control->target.handler.action));
			break;
		}
		CHECK(modifier_hint);
		CHECK(profile_hints);
		CHECK(p.model->front().trade_view.expanded_estimate);
		CHECK(p.model->front().trade_view.expanded);
		CHECK(p.model->front().trade_view.results);
	}

	TEST_CASE("Evaluate shares the measured remainder between the item and results on the first frame")
	{
		using namespace retinue;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		constexpr double scale = 1.25, x = (32 + 212) * scale;
		for (auto panel : {Panel::evaluate, Panel::market})
		{
			bool saved = panel == Panel::market;
			CAPTURE(saved);
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.files.settings.scale = scale;
					m.open(panel);
					auto& t = m.front().trade_view;
					if (saved) t.draft.copied_item = "saved ring";
					auto& item = t.item.emplace();
					item.base = "Gold Ring";
					item.name = "Storm Band";
					item.rarity = "Rare";
					item.level = 82;
					t.expanded = true;
					t.results.emplace().listings.resize(8);
					if (saved)
					{
						t.estimates.emplace_back().value = 40;
						t.expanded_estimate = true;
						t.estimates.front().lowering = {"one", "two", "three"};
					}
					return true;
				});
			// Clamp to the last legal origin: 640 logical points for Evaluate,
			// only 380 for a saved item in the independently draggable Market.
			p.position(panel).set({32, 1000});
			auto tree = overlay(p, art, 1280, 800);
			ui::Layout frame;
			auto solve = [&]
			{
				compute::Graph graph;
				auto layout =
					ui::arrange(graph, test::take(tree.update(ui::Time{}, true)), {1280, 800}, art->fonts, frame);
				frame = test::take(test::run(pool, std::move(graph), layout).second.get());
			};
			if (!saved)
			{
				solve();
				auto bottom = frame->ink->bounds().bottom();
				REQUIRE(bottom < 800);
				auto rows = frame->scroll_at({x, bottom - 28 * scale});
				REQUIRE(rows);
				CHECK(rows->viewport.height == 256 * scale);
				CHECK(rows->maximum == 0);
				CHECK_FALSE(frame->pick({x, bottom + 1}).control);
			}
			p.model.update(
				[saved](Model& m)
				{
					auto& t = m.front().trade_view;
					t.item->properties.resize(40);
					for (auto& property : t.item->properties) property.text = "Armour: 362";
					if (!saved) t.results->listings.resize(1);
					return true;
				});
			solve();
			auto item = frame->scroll_at({x, ((saved ? 260 : 0) + 100) * scale});
			auto rows = frame->scroll_at({x, 800 - 28 * scale});
			REQUIRE(item);
			REQUIRE(rows);
			CHECK(item->maximum > 0);
			CHECK(item->viewport.y == doctest::Approx(((saved ? 260 : 0) + 94) * scale));
			CHECK(rows->viewport.bottom() == doctest::Approx(800 - 12 * scale));
			CHECK(rows->viewport.height == doctest::Approx(32 * scale));
			CHECK_FALSE(frame->scroll_at({x, 799}));
			if (!saved)
			{
				CHECK(rows->maximum == 0);
				CHECK(item->viewport.height > 300 * scale);
				continue;
			}
			auto details = frame->scroll_at({x, item->viewport.bottom() + 4});
			REQUIRE(details);
			CHECK(details->maximum > 0);
			CHECK(item->viewport.height == doctest::Approx(60 * scale));
			REQUIRE(rows->maximum > 0);
			p.model->front().results.jump(rows->maximum, rows->maximum);
			solve();
			auto last = frame->scroll_at({x, rows->viewport.bottom() - 1});
			REQUIRE(last);
			CHECK(last->offset == rows->maximum);
			auto stationary = frame->scroll_at({x, item->viewport.y + 1});
			REQUIRE(stationary);
			CHECK(stationary->offset == 0);
		}
	}

	TEST_CASE("Evaluate expands from Search to results and can reverse in flight")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& item = m.front().trade_view.item.emplace();
				item.rarity = "Rare";
				item.base = "Gold Ring";
				item.level = 82;
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 900, 800);
		compute::Executor pool(2);
		ui::Surface surface{{900, 800}};
		auto buffer = test::take(paint::Buffer::allocate({900, 800}));
		auto paint = [&](std::chrono::milliseconds time)
		{
			compute::Graph graph;
			auto target = test::take(surface.draw(graph, std::move(buffer), test::take(tree.update(ui::Time{} + time)),
				{900, 800}, art->fonts, {ui::Time{} + time}));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			buffer = std::move(frame).release();
			// The clear inner margin measures the backdrop independently of
			// entering and departing rows, including during a reversal.
			for (int y = 799; y >= 0; --y)
			{
				if (!(buffer.pixels()[y * 900 + 175] >> 24)) continue;
				auto below = buffer.pixels().subspan((y + 1) * 900);
				CHECK(std::none_of(below.begin(), below.end(), [](auto p) { return p >> 24; }));
				return y;
			}
			return -1;
		};
		auto before = paint(0ms);
		REQUIRE(before > 150);
		auto close = surface.accepted()->pick({580, 44});
		REQUIRE(close.control);
		REQUIRE(close.control->target.handler.role == ui::Role::button);
		tree.pointer(close.control->target.handler.action, false, close.regions);
		paint(1ms);
		CHECK(buffer.pixels()[35 * 900 + 568] == 0xffef4343u);
		tree.pointer({}, false);
		paint(2ms);
		CHECK(buffer.pixels()[35 * 900 + 568] != 0xffef4343u);
		// The range is clickable across the row. Only the item text lights up.
		auto level = surface.accepted()->pick({381, 142});
		REQUIRE(level.control);
		auto margin = buffer.pixels()[142 * 900 + 203];
		auto before_hover = std::vector(buffer.pixels().begin() + 133 * 900, buffer.pixels().begin() + 151 * 900);
		tree.pointer(level.control->target.handler.action, false, level.regions);
		paint(3ms);
		CHECK(buffer.pixels()[142 * 900 + 203] == margin);
		CHECK_FALSE(std::equal(before_hover.begin(), before_hover.end(), buffer.pixels().begin() + 133 * 900));
		tree.pointer({}, false);
		paint(4ms);
		CHECK(std::equal(before_hover.begin(), before_hover.end(), buffer.pixels().begin() + 133 * 900));
		auto show = [&]
		{
			p.model.update(
				[](Model& m)
				{
					m.front().trade_view.expanded = true;
					m.front().trade_view.results.emplace().listings.resize(12);
					return true;
				});
		};
		show();
		CHECK(paint(10ms) == before);
		REQUIRE(surface.moving());
		auto growing = paint(80ms);
		CHECK(growing > before);
		p.action (&Model::toggle_level)();
		CHECK(paint(80ms) == growing);
		CHECK(paint(1200ms) == before);
		CHECK_FALSE(surface.moving());
		show();
		paint(1210ms);
		auto bottom = paint(2400ms);
		CHECK(bottom > growing);
		CHECK_FALSE(surface.moving());
		auto list = surface.accepted()->scroll_at({380., bottom - 48.});
		REQUIRE(list);
		CHECK(list->track.width == 6);
		CHECK_FALSE(list->indicator.rounded);
		REQUIRE(list->thumb.bottom() < list->track.bottom() - 3);
		int x = int(list->track.x + list->track.width / 2), y = int(list->track.bottom() - 3);
		auto track = surface.accepted()->pick({x + .5, y + .5});
		REQUIRE(track.control);
		CHECK(track.control->target.handler.role == ui::Role::thumb);
		CHECK(buffer.pixels()[y * 900 + x] == 0xff474538u);

		// Keep the grid mounted while a disclosure takes space away from it.
		p.model.update(
			[](Model& m)
			{
				auto& t = m.front().trade_view;
				t.estimates.emplace_back().value = 40;
				t.estimates.front().lowering.resize(18, "factor");
				t.expanded_estimate = true;
				return true;
			});
		auto visibleHeight = [&](std::chrono::milliseconds time)
		{
			auto edge = paint(time);
			auto frame = surface.accepted();
			auto grid = frame->scroll_at({380., edge - 24.});
			REQUIRE(grid);
			CHECK(grid->track.width == 6);
			CHECK_FALSE(frame->pick({380., grid->viewport.bottom() - 2}).regions.empty());
			return grid->viewport.height;
		};
		CHECK(visibleHeight(2500ms) == list->viewport.height);
		auto midway = visibleHeight(2590ms);
		CHECK(midway < list->viewport.height);
		CHECK(visibleHeight(2900ms) < midway);
		CHECK_FALSE(tree.animating());
	}

	TEST_CASE("the whole listing previews without stealing a whisper, even under a stationary pointer")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				m.front().trade_view.item.emplace().base = "Ring";
				auto& table = m.front().trade_view.results.emplace();
				table.handle = 7;
				table.next = 12;
				auto& rows = table.listings;
				rows.resize(12);
				rows[0].whisper = "first seller";
				rows[0].item.base = "Gold Ring";
				rows[1].item.base = "Iron Ring";
				m.front().trade_view.expanded = true;
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 720);
		struct Caption : ui::View
		{
			Panels* owner;
			auto body() const
			{
				return ui::Text(owner->model->front().trade_view.item->base);
			}
		};
		auto title = Caption{.owner = &p}.mount();
		test::take(title.update());
		compute::Executor pool(2);
		ui::Surface surface{{1280, 720}};
		session::Controls controls(p);
		controls.attach(&tree);
		auto buffer = test::take(paint::Buffer::allocate({1280, 720}));
		auto solve = [&]
		{
			compute::Graph graph;
			auto target = test::take(
				surface.draw(graph, std::move(buffer), test::take(tree.update()), {1280, 720}, art->fonts, {}));
			auto frame = test::take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			buffer = std::move(frame).release();
			controls.presented(surface.input());
		};
		solve();
		auto& input = surface.input();
		auto bottom = surface.accepted()->ink->bounds().bottom() - 12 - 16;
		auto list = surface.accepted()->scroll_at({500., bottom});
		REQUIRE(list);
		REQUIRE(list->maximum >= 32);
		auto row = [&](double x)
		{
			input.move({list->viewport.x + x, list->viewport.y + 16});
			REQUIRE_FALSE(input.hover().regions.empty());
			controls.reconcile(input);
		};
		row(1);
		CHECK(p.model->front().comparison() == 0);
		CHECK(tree.pending());
		CHECK_FALSE(title.pending());
		solve();
		for (double x : {12., 50., 99., 164., 393.})
		{
			row(x);
			CHECK(p.model->front().comparison() == 0);
		}
		CHECK_FALSE(tree.pending());
		row(269);
		CHECK(p.model->front().comparison() == 0);
		REQUIRE(input.hover().control);
		auto account = input.hover().control->target.handler.action;
		REQUIRE(tree.activate(account));
		CHECK(p.model->copy == "first seller");
		solve();
		p.model->front().results.jump(32, list->maximum);
		solve();
		CHECK(p.model->front().comparison() == 1);
		CHECK(tree.pending());
		auto send = [&](session::Pointer::Phase phase, ui::Point point)
		{
			REQUIRE(controls.deliver(input, session::Pointer{phase, point}, {}));
		};
		auto rail = surface.accepted()->scroll_at({list->viewport.x + 30, list->viewport.y + 16});
		REQUIRE(rail);
		auto y = rail->thumb.y + 3;
		send(session::Pointer::Phase::press, {rail->thumb.x + 2, y});
		REQUIRE(input.captured().control);
		send(session::Pointer::Phase::move, {rail->viewport.x + 30, y});
		REQUIRE_FALSE(input.hover().regions.empty());
		CHECK_FALSE(p.model->front().comparison());
		send(session::Pointer::Phase::release, {rail->viewport.x + 30, y});
		CHECK(p.model->front().comparison().has_value());
		input.leave();
		controls.reconcile(input);
		CHECK_FALSE(p.model->front().comparison());
		row(15);
		REQUIRE(p.model->front().comparison());
		CHECK_FALSE(p.model->front().trade_view.busy(Interest::page));
		p.model->front().results.jump(list->maximum, list->maximum);
		solve();
		CHECK(p.model->front().trade_view.busy(Interest::page));
		session::Poll poll;
		std::optional<Time> until;
		auto now = Clock::now();
		p.watch(poll, until, now);
		REQUIRE(until);
		CHECK(*until <= now);
		p.suspend();
		CHECK_FALSE(p.model->front().comparison());
		p.shortcut(Shortcut::close);
		CHECK_FALSE(p.model->front().comparison());
		CHECK(p.model->front().panel == Panel::hidden);
	}

	TEST_CASE("comparison starts at the card edge over the edit rail and only scales to fit a narrow side")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.front().trade_view;
				auto& item = t.item.emplace();
				item.base = "Gold Ring";
				item.rarity = "Rare";
				item.level = 82;
				t.results.emplace().listings.emplace_back().item = item;
				t.expanded = true;
				m.front().comparison.set(0);
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 900, 800);
		compute::Executor pool(2);
		for (double x : {32., 170., 310.})
		{
			p.position(Panel::evaluate).set({x, 32});
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {900, 800}, art->fonts, {});
			auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
			auto ink = frame->ink->bounds();
			auto right = x < 238.;
			if (right) CHECK(ink.right() == doctest::Approx(std::min(900., x + 424 + 418)));
			else CHECK(ink.x == doctest::Approx(0));
			auto field = frame->pick({x + 464, 145}).control;
			REQUIRE(field);
			CHECK(field->target.handler.role == ui::Role::editor);
			CHECK_FALSE(frame->pick({right ? 800. : 100., 95}).control);
		}
	}

	TEST_CASE("Evaluate header actions track the published item columns and row bounds at fractional scale")
	{
		using namespace retinue;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (double scale : {1., 1.25})
			for (bool gem : {false, true})
			{
				CAPTURE(scale);
				CAPTURE(gem);
				Panels p(Workspace{});
				p.model.update(
					[&](Model& m)
					{
						m.files.settings.scale = scale;
						m.open(Panel::evaluate);
						auto& t = m.front().trade_view;
						auto& item = t.item.emplace();
						item.rarity = gem ? "Gem" : "Unique";
						item.category = gem ? "gem" : "weapon.bow";
						item.base = gem ? "Skill" : "Bow";
						auto now = Clock::now();
						t.search(now);
						trade::Reply table;
						table.revision = t.interest(Interest::search).revision;
						table.league = "Standard";
						auto& rows = table.listings;
						rows.resize(2);
						rows[0].method = "secure";
						rows[1].method = "whisper";
						for (auto& row : rows)
						{
							row.item = item;
							row.whisper = row.method;
							row.currency = "exalted";
							row.amount = 10;
						}
						rows[0].currency = "divine";
						t.deliver(Interest::search, std::move(table), now);
						trade::Reply rates;
						rates.revision = t.interest(Interest::rates).revision;
						rates.league = "Standard";
						rates.rates = {{"divine", 200}, {"exalted", 1}};
						t.deliver(Interest::rates, std::move(rates), now);
						return true;
					});
				auto tree = overlay(p, art, 1600, 1000);
				compute::Graph graph;
				auto layout = ui::arrange(graph, test::take(tree.update()), {1600, 1000}, art->fonts, {});
				auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
				auto list = frame->scroll_at({800., frame->ink->bounds().bottom() - 28 * scale});
				REQUIRE(list);
				auto x = list->viewport.x;
				auto y = list->viewport.y;
				CHECK(frame->pick({x + scale * 45, y + scale * 16}).anchor.has_value());
				CHECK(frame->pick({x + scale * 97, y + scale * 16}).anchor.has_value());
				auto sort = [&](double pos, std::string key)
				{
					auto target = frame->pick({x + scale * pos, y - scale * 16}).control;
					REQUIRE(target);
					REQUIRE(target->target.handler.role == ui::Role::button);
					REQUIRE(tree.activate(target->target.handler.action));
					CHECK(p.model->front().trade_view.draft.sort == key);
				};
				sort(5, "price");
				sort(120, gem ? "gem_level" : "lvl");
				sort(170, gem ? "gem_sockets" : "dps");
				if (gem) sort(207, "quality");
				sort(370, "indexed");
				auto account = frame->pick({x + scale * 265, y + scale * 16});
				REQUIRE(account.control);
				CHECK(account.control->visible.width == doctest::Approx((gem ? 78. : 116.) * scale));
				REQUIRE_FALSE(account.regions.empty());
				auto held = account.control->target.handler.action;
				REQUIRE(tree.activate(held));
				CHECK(p.model->copy == "whisper");
				p.model.update(
					[](Model& m)
					{
						m.copy.clear();
						++m.front().trade_view.publication;
						return true;
					});
				REQUIRE(tree.activate(held));
				CHECK(p.model->copy.empty());
			}
	}

	TEST_CASE("Market applies known listing stats without a second catalog request or an automatic search")
	{
		Model m(Workspace{});
		m.open(Panel::market);
		auto& t = m.front().trade_view;
		t.stat_info = {{"explicit.life", "Life", "explicit", {}, true, {}},
			{"implicit.attribute", "Attribute", "implicit", {}, false, {{"n:7", "Strength"}}}};
		t.draft.groups = {{"and", {{"explicit.life", {15, {}}, {}}}, {}}};
		t.results.emplace().listings.emplace_back().stat_ids = {"implicit.attribute", "explicit.life"};
		t.expanded = true;
		m.front().comparison.set(0);
		m.add_listing_stats(0);
		CHECK_FALSE(t.busy(Interest::listing_stats));
		CHECK_FALSE(t.fetching());
		CHECK_FALSE(m.front().comparison());
		CHECK_FALSE(t.results);
		REQUIRE(t.draft.groups.size() == 2);
		CHECK(t.draft.groups.front().filters.front().bounds.min == 15);
		auto& filters = t.draft.groups.back().filters;
		REQUIRE(filters.size() == 2);
		CHECK(filters[0].option == "n:7");
		CHECK_FALSE(filters[1].bounds.min);
		CHECK(t.active_group == 1);
	}

	TEST_CASE("Market back dismisses details and keeps the active filters")
	{
		Model m(Workspace{});
		m.open(Panel::market);
		m.front().trade_view.results.emplace().listings.resize(1);
		m.show_listing(0);
		CHECK(m.front().detail == 0);
		m.back();
		CHECK_FALSE(m.front().detail);
		CHECK(m.front().trade_view.results.has_value());
	}

	TEST_CASE("exchange notes preserve the reduced whole-lot trade ratio")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		m.front().trade_view.exchange = true;
		auto& row = m.front().trade_view.results.emplace().listings.emplace_back().offers.emplace_back();
		row.amount = 190;
		row.lot = 4;
		row.pay = "exalted";
		m.copy_price(0, 0);
		CHECK(m.copy == "~price 95/2 exalted");
		m.copy.clear();
		row.amount = 4.5;
		m.copy_price(0, 0);
		CHECK(m.copy.empty());
	}

	TEST_CASE("Exchange selections belong to one seller and publication, not the current row order")
	{
		Model m(Workspace{});
		m.toggle_exchange();
		auto& t = m.front().trade_view;
		auto now = Clock::now();
		t.draft.want = {"divine"};
		t.draft.stock.min = 5;
		auto publish = [&]
		{
			t.search(now);
			trade::Reply reply;
			reply.revision = t.interest(Interest::search).revision;
			auto& first = reply.listings.emplace_back();
			first.account = "A";
			first.whisper = "@A {0} for {1}";
			first.offers.push_back({"exalted", 90, "divine", 2, 11, "{0} Exalted", "{0} Divine"});
			if (t.draft.want.size() > 1)
				first.offers.push_back({"exalted", 3, "chaos", 1, 9, "{0} Exalted", "{0} Chaos"});
			auto& other = reply.listings.emplace_back();
			other.account = "B";
			other.whisper = "@B {1} buys {0}";
			other.offers.push_back({"exalted", 100, "divine", 4, 7, "{0} Exalted", "{0} Divine"});
			t.deliver(Interest::search, std::move(reply), now);
			REQUIRE(t.book.rows);
			REQUIRE(t.book.sellers.size() == 2);
			REQUIRE_FALSE(t.busy(Interest::rates));
			REQUIRE_FALSE(t.fetching());
		};
		SUBCASE("grouped: no mixed-unit sort, localized combined whisper and whole-lot stepper")
		{
			t.draft.want.push_back("chaos");
			publish();
			CHECK_FALSE(t.book.sortable);
			REQUIRE(t.book.rows->size() == 5);
			m.sort_by("stock");
			CHECK(t.draft.sort == "price");
			CHECK_FALSE(t.fetching());
			CHECK(t.book.rows->front().seller == 0);
			CHECK(t.book.rows->at(2).offer == 1);
			m.copy_whisper(0);
			CHECK(m.copy == "@A 6 Divine, 5 Chaos for 285 Exalted");
			m.adjust_lots(0, 0, LotChange::maximum);
			m.adjust_lots(0, 0, LotChange::more);
			m.adjust_lots(0, 1, LotChange::minimum);
			m.adjust_lots(0, 1, LotChange::less);
			m.fold_seller(0);
			CHECK(t.book.rows->size() == 3);
			m.copy_whisper(0);
			CHECK(m.copy == "@A 10 Divine, 1 Chaos for 453 Exalted");
			m.copy_whisper(1);
			CHECK(m.copy == "@B 100 Exalted buys 4 Divine");
			m.fold_seller(0);
			REQUIRE(t.book.rows->size() == 5);
			t.results->listings[0].offers[1].receive_text.clear();
			m.copy_whisper(0);
			CHECK(m.copy.empty());
			publish();
			m.copy_whisper(0);
			CHECK(m.copy == "@A 6 Divine, 5 Chaos for 285 Exalted");
		}
		SUBCASE("one pair: order by unit cost or stock locally, without reassigning lots")
		{
			publish();
			REQUIRE(t.book.sortable);
			CHECK(t.book.rows->front().seller == 1);
			auto revision = t.publication;
			m.adjust_lots(0, 0, LotChange::less);
			m.sort_by("stock");
			CHECK(t.book.rows->front().seller == 0);
			m.sort_by("stock");
			CHECK(t.book.rows->front().seller == 1);
			m.copy_whisper(0);
			CHECK(m.copy == "@A 4 Divine for 180 Exalted");
			CHECK(t.publication == revision);
			CHECK_FALSE(t.results->stale);
			CHECK_FALSE(t.fetching());
		}
	}

	TEST_CASE("inbox commands follow stable whispers, stay in direction and distinguish completed from dismissed")
	{
		Model m(Workspace{});
		m.present({.entries = {Offer{"Oak", "Ring", "", "", "", ""}, Offer{"Elm", "Wand", "", "", "", "out"},
					   Offer{"Ash", "Belt", "", "", "", ""}}});
		m.files.settings.offers = true;
		REQUIRE(m.show_offers());
		REQUIRE(m.selected);
		auto old = m.offers[0].id;
		auto belt = m.offers[2].id;
		m.shortcut(Shortcut::next);
		m.shortcut(Shortcut::invite);
		CHECK(m.copy == "/invite Ash");
		m.shortcut(Shortcut::trade_switch);
		REQUIRE(m.outgoing_tab);
		m.shortcut(Shortcut::visit);
		CHECK(m.copy == "/hideout Elm");
		m.shortcut(Shortcut::trade_switch);
		m.respond(OfferAction::dismiss, old);
		m.respond(OfferAction::invite, old);
		CHECK(m.copy == "/hideout Elm");
		CHECK(m.completed.empty());
		m.respond(OfferAction::done, belt);
		REQUIRE(m.completed.size() == 1);
		CHECK(m.completed.front().offer.item == "Belt");
		CHECK(m.outgoing_tab);
		m.shortcut(Shortcut::discard);
		CHECK(m.front().panel == Panel::hidden);
		CHECK(m.offers.empty());
	}

	TEST_CASE("clear offers retires only the displayed inbox, never the trade ledger or later arrivals")
	{
		Model m(Workspace{});
		auto& settings = m.files.settings;
		settings.offers = true;
		settings.alerts = "sound";
		m.stash_open = true;
		m.present({.entries = {Offer{"One", "Ring", "2 exalted", "L"}, Offer{"Two", "Map", "1 exalted", "L"},
					   Offer{"Three", "Gloves", "3 chaos", "L", "Tab", "", 1, 4},
					   Offer{"Four", "Boots", "1 divine", "L", "", "buy"}}});
		REQUIRE(m.offers.size() == 4);
		m.respond(OfferAction::done, m.offers.front().id);
		m.respond(OfferAction::dismiss, m.offers.front().id);
		auto old = m.offers.front().id;
		m.respond(OfferAction::locate, old);
		REQUIRE(m.located());
		auto boundary = m.sequence;
		m.present({.entries = {Offer{"Five", "Bow", "1 chaos", "L", "", "buy"}}});
		m.clear_offers(boundary);
		CHECK_FALSE(m.marker);
		REQUIRE(m.offers.size() == 1);
		CHECK(m.offers.front().offer.player == "Five");
		CHECK(m.selected == 0);
		CHECK(m.outgoing_tab);
		m.respond(OfferAction::invite, old);
		CHECK(m.copy.empty());
		m.sounds.enqueue(Cue::listing);
		m.folded = true;
		m.clear_offers(m.sequence);
		CHECK(m.offers.empty());
		CHECK_FALSE(m.selected);
		CHECK_FALSE(m.folded);
		CHECK(settings.offers);
		CHECK(m.completed.size() == 1);
		CHECK(m.dismissed.size() == 1);
		CHECK(m.ledger.earned == 2);
		auto remaining = m.sounds.take(settings);
		REQUIRE(remaining);
		CHECK(remaining->cue == Cue::listing);
		CHECK(m.sounds.empty());
		m.present({.entries = {Offer{"Six", "Flask", "2 chaos", "L"}}});
		m.clear_history();
		CHECK(m.offers.size() == 1);
		CHECK(m.completed.empty());
		CHECK(m.dismissed.empty());
		CHECK(m.ledger.count == 0);
		m.manage_offers();
		m.offer_tab(1);
		CHECK_FALSE(m.selected);
		m.open(Panel::hidden);
		CHECK(m.selected == 0);
		CHECK_FALSE(m.outgoing_tab);
	}

	TEST_CASE("mounted trade settings keep actions with their owner across publications")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.files.settings.scale = 1;
				m.open(Panel::settings);
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 900);
		compute::Executor pool(2);
		ui::Layout frame;
		auto layout = [&]
		{
			compute::Graph graph;
			auto task = ui::arrange(graph, test::take(tree.update()), {1280, 900}, art->fonts, frame);
			frame = test::take(test::run(pool, std::move(graph), task).second.get());
		};
		auto buttons = [&](double width)
		{
			std::vector<ui::Control> matches;
			auto first = frame->tab({}, false);
			auto next = first;
			while (next)
			{
				if (next->visible.width == width) matches.push_back(*next);
				next = frame->tab(next->target, false);
				if (next && next->target == first->target) break;
			}
			return matches;
		};

		SUBCASE("an unchanged ticket refreshes its action guard and removal retires it")
		{
			p.model.update(
				[](Model& m)
				{
					m.open(Panel::hidden);
					m.files.settings.offers = true;
					m.files.settings.inbox.collapse = false;
					m.present({.entries = {Offer{"Ada", "Ring", "1 exalted", "L"}}});
					return true;
				});
			layout();
			auto commands = buttons(60);
			REQUIRE(commands.size() == 5);
			auto invite = commands.front().target.handler.action;
			p.model.update(
				[](Model& m)
				{
					++m.generation;
					return true;
				});
			REQUIRE(tree.activate(invite));
			CHECK(p.model->copy.empty());
			layout();
			REQUIRE(tree.activate(invite));
			CHECK(p.model->copy == "/invite Ada");
			p.action(&Model::clear_offers, p.model->sequence)();
			layout();
			CHECK_FALSE(tree.activate(invite));
		}

		SUBCASE("a new first trade cannot take over the previous Kick action")
		{
			p.action(&Model::settings_screen, SettingsPage::session)();
			layout();
			auto tabs = buttons(126);
			REQUIRE(tabs.size() >= 3);
			REQUIRE(tree.activate(tabs[2].target.handler.action));
			REQUIRE(p.model->preferences.recap == RecapPage::trades);
			auto complete = [&](std::string player)
			{
				p.model.update(
					[&](Model& m)
					{
						m.present({.entries = {Offer{player, "Ring", "1 exalted", "L"}}});
						m.respond(OfferAction::done, m.offers.back().id);
						return true;
					});
				layout();
			};
			complete("Ada");
			auto before = buttons(80);
			REQUIRE(before.size() == 1);
			complete("Lin");
			auto after = buttons(80);
			REQUIRE(after.size() == 2);
			CHECK(after[1].target == before[0].target);
			CHECK(after[0].target != before[0].target);
			REQUIRE(tree.activate(before[0].target.handler.action));
			CHECK(p.model->copy == "/kick Ada");
			p.action (&Model::clear_history)();
			layout();
			CHECK_FALSE(tree.activate(before[0].target.handler.action));
		}

		SUBCASE("selection requests cannot cross a settings generation")
		{
			p.action(&Model::settings_screen, SettingsPage::replies)();
			layout();
			auto tabs = buttons(126);
			REQUIRE(tabs.size() >= 3);
			REQUIRE(tree.activate(tabs[1].target.handler.action));
			CHECK(p.model->preferences.reply == ReplyGroup::incoming);
			p.action(&Model::settings_screen, SettingsPage::warnings)();
			REQUIRE(tree.activate(tabs[2].target.handler.action));
			CHECK(p.model->preferences.reply == ReplyGroup::quick);
			layout();
			auto groups = buttons(91);
			REQUIRE(groups.size() == hazard_groups.size());
			REQUIRE(tree.activate(groups[1].target.handler.action));
			CHECK(p.model->preferences.warning_group == 1);
		}

		SUBCASE("muting a cue retires its Play action and keeps the footprint blocked")
		{
			p.action(&Model::settings_screen, SettingsPage::offers)();
			auto volume = [&](unsigned amount)
			{
				p.model.update(
					[&](Model& m)
					{
						auto& inbox = m.files.settings.inbox;
						inbox.request_sound = true;
						inbox.request_volume = amount;
						inbox.arrival_sound = false;
						return true;
					});
				layout();
			};
			volume(50);
			auto play = buttons(68);
			REQUIRE(play.size() == 1);
			auto box = play.front().visible;
			volume(0);
			CHECK(buttons(68).empty());
			CHECK_FALSE(tree.activate(play.front().target.handler.action));
			auto hit = frame->pick({box.x + box.width / 2, box.y + box.height / 2});
			REQUIRE(hit.control);
			CHECK_FALSE(hit.control->target.handler.action.command);
		}
	}

	TEST_CASE("trade sounds coalesce bursts without dropping other events or chiming for sellers")
	{
		using namespace std::chrono_literals;
		Model m(Workspace{});
		auto& s = m.files.settings;
		s.offers = true;
		s.inbox.request_volume = 35;
		s.inbox.arrival_volume = 60;
		s.alerts = "sound";
		auto start = Clock::now();
		Offer ring{"A", "Ring", "1 exalted", "Test"};
		m.present(
			{.entries = {Offer{"Seller", "Boots", "3 chaos", "Test", "", "buy"}, Presence{"Seller", true}}}, start);
		CHECK(m.sounds.empty());
		m.present({.entries = {ring, Offer{"A", "Bow", "2 exalted", "Test"}, Presence{"A", true}}}, start);
		m.sounds.enqueue(Cue::listing);
		m.sounds.enqueue(Cue::request);
		auto expect = [&](Cue kind, unsigned volume)
		{
			auto next = m.sounds.take(s);
			REQUIRE(next);
			CHECK(next->cue == kind);
			CHECK(next->volume == volume);
		};
		expect(Cue::request, 35);
		expect(Cue::arrival, 60);
		expect(Cue::listing, 75);
		CHECK(m.sounds.empty());
		m.present({.entries = {ring, Presence{"A", false}, Presence{"A", true}}}, start + 1s);
		CHECK(m.sounds.empty());
		m.present({.entries = {ring, Presence{"A", false}, Presence{"A", true}}}, start + 7s);
		s.inbox.request_sound = false;
		expect(Cue::arrival, 60);
		m.change_sound(Cue::request, SoundEdit::preview);
		CHECK(m.sounds.empty());
		m.change_sound(Cue::arrival, SoundEdit::preview);
		expect(Cue::arrival, 60);
		m.change_sound(Cue::arrival, SoundEdit::toggle);
		REQUIRE(m.pending_settings);
		CHECK_FALSE(m.pending_settings->inbox.arrival_sound);
		CHECK(m.pending_settings->inbox.arrival_volume == 60);
		m.sounds.enqueue(Cue::listing);
		s.alerts = "silent";
		CHECK_FALSE(m.sounds.take(s));
	}

	TEST_CASE("only valid stash cells constrain a tab to quad and outgoing filters keep the selected buyer")
	{
		Model m(Workspace{});
		m.files.settings.offers = true;
		m.stash_open = true;
		m.present({.entries = {Offer{"Seller", "Boots", "3 chaos", "L", "", "buy"},
					   Offer{"A", "Gold Ring", "1 chaos", "L", "A", "", 2, 4},
					   Offer{"B", "Bow", "1 chaos", "L", "A", "", 18, 22},
					   Offer{"C", "Flask", "2 chaos", "L", "B", "", 27, 2}}});
		m.direction(false);
		REQUIRE(m.offers.size() == 4);
		auto id = m.offers[2].id;
		m.respond(OfferAction::locate, id);
		REQUIRE(m.located());
		CHECK(m.needs_quad("A"));
		CHECK_FALSE(m.needs_quad("B"));
		m.respond(OfferAction::quad, id);
		REQUIRE(m.located());
		CHECK(m.located()->marker(1920, 1080));
		auto settings = m.files.settings;
		settings.outgoing = false;
		m.reconcile_inbox(settings);
		REQUIRE(m.located());
		CHECK(m.located()->id == id);
		CHECK(m.selected == 1);
		m.respond(OfferAction::locate, m.offers.back().id);
		CHECK_FALSE(m.marker);
	}

	TEST_CASE("stash actions use stable whisper identities and game coordinates")
	{
		Model m(Workspace{});
		m.files.settings.offers = true;
		retinue::poe2::state::Snapshot game;
		game.scene = "in_game";
		game.player.emplace().life = 5;
		game.panels["stash"] = true;
		m.observe_inbox(&game);
		m.present({.entries = {Offer{"One", "3 x Thunder, Waystone (Tier 15)", "1 divine", "L", "Maps", "", 2, 3},
					   Offer{"Two", "Gold Ring", "1 exalted", "L", "Maps", "", 5, 6}}});
		REQUIRE(m.offers.size() == 2);
		auto id = m.offers[0].id;
		CHECK(m.offers[0].search.name == "Thunder, Waystone");
		CHECK(StashQuery::parse("invalid\nname").name.empty());
		m.respond(OfferAction::copy_item, id);
		CHECK(m.copy == "Thunder Waystone tier:15");
		m.offers[0].search.type = "Waystone";
		m.respond(OfferAction::copy_type, id);
		CHECK(m.copy == "\"Waystone\"");
		m.respond(OfferAction::locate, id);
		REQUIRE(m.located());
		auto normal = m.located()->marker(1920, 1080);
		REQUIRE(normal);
		m.respond(OfferAction::folder, id);
		m.respond(OfferAction::quad, id);
		REQUIRE(m.located());
		auto quad = m.located()->marker(1920, 1080);
		REQUIRE(quad);
		CHECK(quad->width == normal->width / 2);
		CHECK(m.offers[1].grid.quad);
		CHECK(m.offers[1].grid.folder);
		game.panels["stash"] = false;
		m.observe_inbox(&game);
		CHECK_FALSE(m.located());
		m.respond(OfferAction::locate, id);
		CHECK_FALSE(m.marker);
	}

	TEST_CASE("automatic trade placement clears the open stash without moving a pinned position")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.files.settings.offers = true;
				m.present({.entries = {Offer{"A", "Gold Ring", "1 exalted", "L", "Maps", "", 7, 3}}});
				m.stash_open = true;
				m.respond(OfferAction::locate, m.offers.front().id);
				return true;
			});
		REQUIRE(p.model->located());
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		auto arrange = [&](int width, int height)
		{
			auto tree = overlay(p, art, width, height);
			compute::Graph graph;
			auto layout =
				ui::arrange(graph, test::take(tree.update()), {double(width), double(height)}, art->fonts, {});
			return test::take(test::run(pool, std::move(graph), layout).second.get());
		};
		auto small = arrange(900, 800);
		CHECK_FALSE(small->hit({260, 180}));
		CHECK(small->hit({505, 14}));
		auto full = arrange(1920, 1080);
		CHECK(full->hit({950, 14}));
		CHECK_FALSE(full->hit({1270, 14}));
		p.model.update(
			[](Model& m)
			{
				m.files.settings.inbox.position = std::array{0u, 0u};
				m.files.settings.inbox.pinned = true;
				return true;
			});
		CHECK(arrange(900, 800)->hit({16, 12}));
	}

	TEST_CASE("the offer window coexists with companion windows but yields to game panels, death and lost observations")
	{
		using namespace retinue;
		Model m(Workspace{});
		m.files.settings.offers = true;
		m.files.settings.inbox.visibility = "always";
		poe2::state::Snapshot s;
		s.scene = "in_game";
		s.player.emplace().life = 50;
		s.panels["inventory"] = true;
		s.panels["stash"] = true;
		m.observe_inbox(&s);
		CHECK(m.show_offers());
		s.panels["skills"] = true;
		m.observe_inbox(&s);
		CHECK_FALSE(m.show_offers());
		s.panels.clear();
		s.player->life = 0;
		m.observe_inbox(&s);
		CHECK_FALSE(m.show_offers());
		s.player->life = 1;
		m.observe_inbox(&s);
		m.open(Panel::notebook);
		m.present({.entries = {Offer{"A", "Ring", "1 exalted", "Test", "", ""}}});
		CHECK(m.show_offers());
		CHECK(m.front().panel == Panel::notebook);
		m.shortcut(Shortcut::hud);
		CHECK(m.show_offers());
		CHECK(m.top() == Panel::settings);
		m.open(Panel::hidden);
		CHECK(m.show_offers());
		m.observe_inbox(nullptr);
		CHECK_FALSE(m.show_offers());
		CHECK(m.offers.size() == 1);
	}

	TEST_CASE("removing an offer follows arrival order without changing direction or retargeting another selection")
	{
		Model m(Workspace{});
		m.files.settings.outgoing = true;
		auto offer = [](std::string who, bool outgoing = false)
		{
			return Offer{who, "Ring", "1 divine", "L", "", outgoing ? "buy" : ""};
		};
		m.present({.entries = {offer("A"), offer("B"), offer("Seller", true), offer("C"), offer("D")}});
		auto target = [&]
		{
			REQUIRE(m.selected);
			REQUIRE(*m.selected < m.offers.size());
			return m.offers[*m.selected].offer.player;
		};
		m.shortcut(Shortcut::next);
		CHECK(target() == "B");
		m.shortcut(Shortcut::discard);
		CHECK(target() == "C");
		m.respond(OfferAction::dismiss, m.offers.front().id);
		CHECK(target() == "C");
		m.shortcut(Shortcut::finish);
		CHECK(target() == "D");
		m.present({.entries = {offer("E")}});
		CHECK(target() == "D");
		m.shortcut(Shortcut::previous);
		CHECK(target() == "E");
		m.shortcut(Shortcut::discard);
		CHECK(target() == "D");
		m.shortcut(Shortcut::discard);
		CHECK(target() == "Seller");
		CHECK(m.outgoing_tab);
		CHECK(m.completed.size() == 1);
		m.shortcut(Shortcut::finish);
		CHECK_FALSE(m.selected);
	}

	TEST_CASE("offer keyboard focus stays visible and ordinary scrolling never selects a trader")
	{
		using namespace retinue;
		compute::Executor pool(2);
		auto art = test::take(open_art(TEST_ART "/poe2"));
		for (bool bottom : {false, true})
		{
			CAPTURE(bottom);
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.files.settings.scale = 1.25;
					m.files.settings.offers = true;
					m.files.settings.inbox.bottom_up = bottom;
					for (int i = 0; i < 6; ++i)
						m.present({.entries = {Offer{"P" + std::to_string(i), "Ruby", "1 exalted", "L", "", ""}}});
					return true;
				});
			auto tree = overlay(p, art, 1280, 900);
			ui::Layout frame;
			auto layout = [&]
			{
				compute::Graph graph;
				auto task = ui::arrange(graph, test::take(tree.update()), {1280, 900}, art->fonts, frame);
				frame = test::take(test::run(pool, std::move(graph), task).second.get());
				frame->publishScroll(tree);
			};
			layout();
			auto high = p.model->inbox_scroll();
			CHECK((high > 0) == bottom);
			p.shortcut(Shortcut::previous);
			layout();
			REQUIRE(p.model->selected == 5);
			CHECK((p.model->inbox_scroll() == 0) == bottom);
			p.model->inbox_scroll.set(18);
			layout();
			CHECK(p.model->inbox_scroll() == 18);
			p.model.update(
				[](Model& m)
				{
					m.present({.entries = {Offer{"New", "Gold", "1 divine", "L", "", ""}}});
					return true;
				});
			layout();
			CHECK(p.model->selected == 5);
			CHECK((p.model->inbox_scroll() > 18) == bottom);
			p.shortcut(Shortcut::invite);
			CHECK(p.model->copy == "/invite P5");
			p.shortcut(Shortcut::next);
			layout();
			CHECK(p.model->selected == 6);
			CHECK((p.model->inbox_scroll() == 0) == bottom);
		}
	}

	TEST_CASE("hovering Whisper keeps the original prefix action and opens custom replies beyond the scroller")
	{
		using namespace retinue;
		using session::Pointer;
		compute::Executor pool(2);
		auto art = test::take(open_art(TEST_ART "/poe2"));
		for (bool bottom : {false, true})
			for (double scale : {1., 1.25, 2.})
				for (bool third : {false, true})
				{
					CAPTURE(bottom);
					CAPTURE(scale);
					CAPTURE(third);
					Panels p(Workspace{});
					p.model.update(
						[&](Model& m)
						{
							m.files.settings.scale = scale;
							m.files.settings.offers = true;
							m.files.settings.inbox.bottom_up = bottom;
							m.files.settings.replies.entries(ReplyGroup::incoming) = {
								"Hi {trader}", "I have {itemname} in {area}"};
							if (third) m.files.settings.replies.entries(ReplyGroup::incoming).push_back("Goodbye");
							m.area_name = "Camp";
							m.present({.entries = {Offer{"Ada", "Ruby Ring", "2 exalted", "Test", "", ""}}});
							return true;
						});
					auto tree = overlay(p, art, 1600, 1280);
					ui::Surface surface{{1600, 1280}};
					auto& input = surface.input();
					session::Controls controls(p);
					controls.attach(&tree);
					auto solve = [&]
					{
						compute::Graph graph;
						auto task = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({1600, 1280})),
							test::take(tree.update()), {1600, 1280}, art->fonts, {}));
						auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
						REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
						controls.presented(input);
					};
					solve();
					auto first = input.accepted()->tab({}, false);
					REQUIRE(first);
					auto button = first;
					auto center = [](ui::Rect r)
					{
						return ui::Point{r.x + r.width / 2, r.y + r.height / 2};
					};
					// Help text and the reply popup both use hover anchors.
					for (;;)
					{
						auto pos = center(button->visible);
						if (input.accepted()->pick(pos).anchor)
						{
							REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::move, pos}, {}));
							if (p.whisper()) break;
						}
						button = input.accepted()->tab(button->target, false);
						REQUIRE(button);
						REQUIRE(button->target != first->target);
					}
					auto pos = center(button->visible);
					solve();
					REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, pos}, {}));
					REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, pos}, {}));
					CHECK(p.model->copy == "@Ada ");
					// Two replies fit below the bottom-up row over the caption and tabs; three flip above.
					ui::Point choice{pos.x,
						bottom && third ? button->visible.y - scale * 40 : button->visible.bottom() + scale * 40};
					REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::move, choice}, {}));
					REQUIRE(p.whisper());
					REQUIRE(input.hover().anchor);
					CHECK(input.hover().anchor->continuation);
					CHECK_FALSE(input.hover().scroll);
					solve();
					REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, choice}, {}));
					solve();
					REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, choice}, {}));
					CHECK(p.model->copy == "@Ada I have Ruby Ring in Camp");
					REQUIRE(input.hover().control);
					auto old = input.hover().control->target.handler.action;
					p.action(&Model::respond, OfferAction::dismiss, p.model->offers.front().id)();
					solve();
					CHECK_FALSE(p.whisper());
					CHECK_FALSE(tree.activate(old));
				}
	}

	TEST_CASE("Enter commits the reply editor over Evaluate without submitting an item search")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.action(&Model::open, Panel::evaluate)();
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::replies)();
		p.action(&Model::edit_reply, ReplyGroup::incoming, 0u)();
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 900);
		compute::Executor pool(2);
		ui::Surface surface{{1280, 900}};
		session::Controls controls(p);
		controls.attach(&tree);
		compute::Graph graph;
		auto task = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({1280, 900})),
			test::take(tree.update()), {1280, 900}, art->fonts, {}));
		auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		controls.presented(input);
		auto first = input.accepted()->tab({}, false);
		REQUIRE(first);
		auto field = first;
		while (!field->field)
		{
			field = input.accepted()->tab(field->target, false);
			REQUIRE(field);
			REQUIRE(field->target != first->target);
		}
		auto box = field->visible;
		ui::Point point{box.x + 5, box.y + 5};
		using session::Key;
		using session::Pointer;
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, point}, {}));
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, point}, {}));
		REQUIRE(controls.editor());
		REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, "Hi {trader}", true}, {}));
		REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
		REQUIRE(p.model->pending_settings);
		CHECK(p.model->pending_settings->replies.entries(ReplyGroup::incoming) ==
			  std::vector<std::string>{"Hi {trader}"});
		CHECK_FALSE(p.model->primary.trade_view.busy(Interest::search));
	}

	TEST_CASE("duplicates and stale reply targets do not double count or copy commands for another trader")
	{
		using namespace std::chrono_literals;
		Model m(Workspace{});
		m.files.settings.replies.entries(ReplyGroup::incoming) = {
			"Hello {trader}: {itemname} for {price} at {area} ({player})"};
		m.area_name = "Camp";
		m.player_name = "Self";
		auto start = Clock::now();
		Offer sale{"Ada", "{area} Amulet", "2 exalted", "Test", "", ""};
		m.present({.entries = {sale}}, start);
		REQUIRE(m.offers.size() == 1);
		auto id = m.offers.front().id;
		m.present({.entries = {sale}}, start + 2s);
		m.present({.entries = {sale}}, start + 20s);
		REQUIRE(m.offers.size() == 1);
		CHECK(m.offers.front().id == id);
		REQUIRE(m.reply_example(ReplyGroup::incoming, 0));
		CHECK_FALSE(m.reply_example(ReplyGroup::outgoing, 0));
		CHECK(m.expand_reply(*m.reply_example(ReplyGroup::incoming, 0), "{itemname} {area}") == "{area} Amulet Camp");
		m.send_reply(id, ReplyGroup::incoming, 0);
		CHECK(m.copy == "@Ada Hello Ada: {area} Amulet for 2 exalted at Camp (Self)");
		m.copy.clear();
		m.respond(OfferAction::done, id);
		CHECK(m.copy.empty());
		CHECK(m.ledger.earned == 2);
		m.present({.entries = {sale}}, start + 21s);
		m.send_reply(id, ReplyGroup::incoming, 0);
		CHECK(m.copy.empty());
		m.files.settings.inbox.party = true;
		m.respond(OfferAction::done, m.offers.front().id);
		CHECK(m.copy == "/kick Ada");
		CHECK(m.ledger.earned == 4);
		m.clear_history();
		CHECK(m.ledger.count == 0);
	}

	TEST_CASE("ledger values complete baskets once, rejects stale quotes and never revalues across leagues")
	{
		using namespace std::chrono_literals;
		Ledger ledger;
		ledger.record({"A", "Ring", "1 exalted, 2 chaos", "Test", "", ""});
		ledger.record({"B", "Buy", "0,5 exalted", "Test", "", "offer"});
		ledger.record({"C", "Map", "1,000 exalted", "Test", "", ""});
		ledger.record({"D", "Map", "2 exalted", "Another", "", ""});
		CHECK(ledger.count == 4);
		CHECK(ledger.valued == 1);
		CHECK(ledger.spent == .5);
		CHECK(ledger.earned == 0);
		auto now = Clock::now();
		auto request = ledger.request(now);
		REQUIRE(request);
		auto& prices = std::get<trade::Prices>(request->operation);
		CHECK(prices.rates);
		CHECK(prices.league == "Test");
		CHECK(prices.quote == "exalted");
		CHECK(prices.instruments == std::vector<std::string>{"chaos"});
		trade::Reply rates;
		rates.revision = request->revision;
		rates.rates.push_back({"chaos", 4});
		ledger.deliver(rates, now);
		CHECK(ledger.earned == 9);
		CHECK(ledger.valued == 2);
		CHECK_FALSE(ledger.request(now + 10s));
		auto stale = ledger.request(now + 301s);
		REQUIRE(stale);
		ledger.cycle();
		auto next = ledger.request(now + 302s);
		REQUIRE(next);
		rates.revision = stale->revision;
		rates.rates = {{"exalted", 50}};
		ledger.deliver(rates, now + 303s);
		CHECK(ledger.pending());
		CHECK(ledger.valued == 0);
		rates.revision = next->revision;
		rates.rates = {{"exalted", .25}};
		ledger.deliver(rates, now + 304s);
		CHECK(ledger.valued == 2);
		CHECK(ledger.earned == 2.25);
		CHECK(ledger.spent == .125);
	}

	TEST_CASE("a failed or conflicting currency reply cannot value a sale")
	{
		Ledger ledger;
		ledger.record({"A", "Ring", "1 exalted, 2 chaos", "Test", "", ""});
		ledger.record({"B", "Bow", "3 exalted", "Test", "", ""});
		auto now = Clock::now();
		for (auto reason : {"failure", "different", "stale", "conflict"})
		{
			auto request = ledger.request(now);
			REQUIRE(request);
			trade::Reply rates;
			rates.revision = request->revision;
			rates.rates = {{"chaos", 4}};
			if (std::string_view(reason) == "failure") rates.status = "unavailable";
			else if (std::string_view(reason) == "different") rates.league = "Other";
			else if (std::string_view(reason) == "stale") rates.stale = true;
			else rates.rates.push_back({"chaos", 9});
			ledger.deliver(rates, now);
			CHECK(ledger.valued == 1);
			CHECK(ledger.earned == 3);
			REQUIRE(ledger.refresh());
			now = *ledger.refresh();
		}
	}

	TEST_CASE("the notebook renders Markdown without embedded resources and rejects stale writes")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		auto pattern = (std::filesystem::temp_directory_path() / "retinue-notebook-XXXXXX").string();
		REQUIRE(::mkdtemp(pattern.data()));
		struct Temp
		{
			std::filesystem::path root;
			~Temp()
			{
				std::error_code ec;
				std::filesystem::remove_all(root, ec);
			}
		} temp{pattern};
		compute::Executor pool(2);
		Panels p(Workspace::open(temp.root));
		p.shortcut(Shortcut::notes);
		p.action(&Model::edit_note, 0)();
		p.field(note_title).set("Map");
		p.field(note_text).set(
			"# Before leaving\n\n3. **Find** [camp](https://example.com)\n4. ![Map](file:///map.png)\n\n---\n\n~~~\nabc\n~~~");
		auto save = [&]
		{
			p.action(&Model::update_note, NoteEdit::save)();
			p.advance(pool, Clock::now());
			REQUIRE(p.model->saving);
			session::Poll poll;
			std::optional until = Clock::now() + 5s;
			p.watch(poll, until, Clock::now());
			REQUIRE(poll.wait(until));
			p.advance(pool, Clock::now());
			REQUIRE_FALSE(p.model->saving);
		};
		save();
		REQUIRE(p.model->content.page == NotePage::read);
		auto& blocks = p.model->content.blocks;
		REQUIRE(blocks.size() == 5);
		CHECK(blocks[0].kind == NoteBlock::Kind::heading);
		CHECK(blocks[1].text == "3. Find camp");
		CHECK(blocks[2].text == "4. Map");
		CHECK(blocks[3].kind == NoteBlock::Kind::rule);
		CHECK(blocks[4].kind == NoteBlock::Kind::code);
		auto other = Workspace::open(temp.root);
		REQUIRE(other.notes.size() == 1);
		other.notes.front().title = "External";
		REQUIRE(other.save(Document::notes));
		p.action(&Model::update_note, NoteEdit::edit)();
		p.field(note_title).set("Retry");
		save();
		CHECK_FALSE(p.model->status.empty());
		CHECK(p.model->files.notes.front().title == "Map");
		REQUIRE(p.model->editing);
		CHECK(p.model->editing->title == "Retry");
		CHECK(Workspace::open(temp.root).notes.front().title == "External");
	}

	TEST_CASE("image notes decode only local paths and a retired request cannot replace its successor")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		compute::Executor pool(2);
		Panels p(Workspace{});
		p.shortcut(Shortcut::notes);
		p.action(&Model::edit_note, 0)();
		p.action(&Model::update_note, NoteEdit::kind)();
		p.field(note_text).set("https://example.com/image.png");
		p.action(&Model::update_note, NoteEdit::preview)();
		CHECK(p.model->content.page == NotePage::edit);
		p.field(note_text).set(TEST_ART "/poe2/frames/close.png");
		p.action(&Model::update_note, NoteEdit::preview)();
		p.advance(pool, Clock::now());
		auto wait = [&]
		{
			session::Poll poll;
			std::optional until = Clock::now() + 5s;
			p.watch(poll, until, Clock::now());
			REQUIRE(poll.wait(until));
			p.advance(pool, Clock::now());
		};
		wait();
		REQUIRE(p.model->content.image);
		CHECK(p.model->content.image->width() > 0);
		p.shortcut(Shortcut::close);
		p.action(&Model::update_note, NoteEdit::preview)();
		p.advance(pool, Clock::now());
		p.shortcut(Shortcut::close);
		p.field(note_text).set(TEST_ART "/poe2");
		p.action(&Model::update_note, NoteEdit::preview)();
		p.advance(pool, Clock::now());
		wait();
		CHECK_FALSE(p.model->content.error.empty());
		CHECK_FALSE(p.model->content.image);
	}

	TEST_CASE("hold wheels use final direction, ignore empty sectors, and cancel at center or focus loss")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				auto& s = m.files.settings;
				s.wheel = s.stash_wheel = s.command_wheel = true;
				s.presets = {{"Map", "Waystone", 0, true}, {"Ring", "Ring", 0, true}, {"Home", "/hideout", 0, false}};
				m.files.notes.push_back({"Title", "N", {"text"}});
				m.begin_wheel(Shortcut::notes, {.5, .5});
				return true;
			});
		REQUIRE(p.model->wheel);
		p.suspend();
		CHECK_FALSE(p.model->wheel);
		p.model.update(
			[](Model& m)
			{
				constexpr ui::Size canvas{1280, 720};
				m.begin_wheel(Shortcut::notes, {.5, .5});
				CHECK(m.steer({0, -50}, canvas, false));
				CHECK(m.front().panel == Panel::notebook);
				CHECK(m.content.page == NotePage::read);
				m.open(Panel::hidden);
				m.begin_wheel(Shortcut::stash, {.5, .5});
				CHECK(m.steer({0, -50}, canvas, true));
				CHECK_FALSE(m.steer({0, -70}, canvas, true));
				CHECK(m.steer({60, -30}, canvas, false));
				CHECK(m.copy == "Ring");
				CHECK(m.front().panel == Panel::hidden);
				m.copy.clear();
				for (auto y : {0., 80.})
				{
					m.begin_wheel(Shortcut::commands, {.5, .5});
					m.steer({0, y}, canvas, false);
					CHECK(m.copy.empty());
					CHECK_FALSE(m.wheel);
				}
				m.begin_wheel(Shortcut::commands, {.5, .5});
				m.steer({0, -70}, canvas, false);
				CHECK(m.copy == "/hideout");
				m.begin_wheel(Shortcut::commands, {.5, .5});
				m.steer({55, -35}, canvas, false);
				CHECK(m.front().panel == Panel::commands);
				CHECK(m.preset->index == 3);
				return true;
			});
	}

	TEST_CASE("wheel release targets the displayed sectors after fitting the overlay and clamping its edges")
	{
		using namespace retinue;
		Model m{Workspace{}};
		m.files.settings.stash_wheel = true;
		m.files.settings.presets = {{"First", "Waystone", 0, true}, {"Second", "Jewel", 0, true}};
		for (auto screen : {ui::Size{800, 570}, ui::Size{1920, 1080}, ui::Size{3840, 1600}})
		{
			auto fit = overlay_scale(screen.width, screen.height, 2.);
			ui::Size canvas{screen.width / fit, screen.height / fit};
			for (auto at : {ui::Point{0, 0}, ui::Point{.99, .99}, ui::Point{.01, .99}, ui::Point{.99, .01}})
			{
				m.begin_wheel(Shortcut::stash, at);
				REQUIRE(m.wheel);
				auto center = m.wheel->center(canvas);
				REQUIRE(center.x >= 112);
				REQUIRE(center.y >= 112);
				REQUIRE(center.x + 112 <= canvas.width);
				REQUIRE(center.y + 142 <= canvas.height);
				auto x = center.x - at.x * canvas.width, y = center.y - at.y * canvas.height;
				m.steer({0, 0}, canvas, false);
				CHECK(m.copy.empty());
				m.begin_wheel(Shortcut::stash, at);
				m.steer({x, y}, canvas, false);
				CHECK(m.copy.empty());
				m.begin_wheel(Shortcut::stash, at);
				m.steer({x, y - 68}, canvas, true);
				REQUIRE(m.wheel->selected == 0);
				m.steer({x + 59, y - 34}, canvas, false);
				CHECK(m.copy == "Jewel");
				m.copy.clear();
			}
		}
	}

	TEST_CASE("note edits have an explicit save boundary and preview never changes the notebook")
	{
		Panels p(Workspace{});
		p.model.update(
			[](Model& m)
			{
				m.files.notes.push_back({"Initial", "N", {"line"}});
				m.open(Panel::notebook);
				return true;
			});
		p.action(&Model::edit_note, 1)();
		auto text = p.field(note_text);
		text.set("draft\n\nline 3\n");
		p.action(&Model::update_note, NoteEdit::preview)();
		REQUIRE(p.model->editing->lines.size() == 4);
		CHECK(p.model->editing->lines.front() == "draft");
		CHECK(p.model->editing->lines[1].empty());
		CHECK(p.model->editing->lines[2] == "line 3");
		CHECK(p.model->editing->lines.back().empty());
		CHECK(p.model->files.notes.front().lines.front() == "line");
		p.shortcut(Shortcut::close);
		CHECK(p.model->content.page == NotePage::edit);
		p.shortcut(Shortcut::close);
		REQUIRE(p.model->editing);
		CHECK(p.model->content.page == NotePage::read);
		CHECK(p.model->editing->lines.front() == "line");
		p.shortcut(Shortcut::close);
		CHECK_FALSE(p.model->editing);
		CHECK_FALSE(p.model->save);
		p.action(&Model::edit_note, 1)();
		text.set("stale");
		p.field(note_title).set("Changed");
		p.action(&Model::update_note, NoteEdit::save)();
		REQUIRE(p.model->save == Document::notes);
		REQUIRE(p.model->pending_notes);
		CHECK(p.model->pending_notes->entries.front().title == "Changed");
		CHECK(p.model->files.notes.front().title == "Initial");
		CHECK(p.model->files.notes.front().lines.front() == "line");
	}

	TEST_CASE("Market library lifetime is independent of the current search including link import")
	{
		Model m(Workspace{});
		m.open(Panel::market);
		auto& t = m.front().trade_view;
		t.draft.league = "Standard";
		t.draft.base = "Gold Ring";
		t.message = "Search on cooldown";
		t.results.emplace().handle = 53;
		t.expanded = true;
		m.front().fields.try_emplace(price_min, "1.50");
		m.front().rows.set(95);
		m.front().results.set(29);
		m.shortcut(Shortcut::market);
		REQUIRE(m.library_visible());
		m.save_search();
		CHECK(m.editor.name == "Gold Ring");
		m.editors(save_name).try_emplace(save_name, "My ring");
		m.show_folders();
		m.shortcut(Shortcut::close);
		CHECK(m.editor.name == "My ring");
		m.shortcut(Shortcut::close);
		CHECK(m.market_page == MarketPage::saved);
		m.share_links();
		auto receive = [&]
		{
			m.editors(import_text).try_emplace(import_text, "https://pathofexile2.com/trade/search/poe2/Old/abc");
			m.import_search();
			trade::Reply reply;
			reply.revision = t.interest(Interest::link).revision;
			reply.draft.emplace().base = "Ruby Ring";
			reply.draft->league = "Old";
			return reply;
		};
		auto failed = receive();
		failed.status = "invalid_link";
		t.deliver(Interest::link, std::move(failed), Clock::now());
		m.transfer_ready(m.market);
		CHECK(t.transfer_message == "invalid_link");
		CHECK(m.market_page == MarketPage::links);
		auto old = receive();
		m.shortcut(Shortcut::market);
		t.deliver(Interest::link, std::move(old), Clock::now());
		m.transfer_ready(m.market);
		REQUIRE_FALSE(m.library_visible());
		CHECK(m.text(price_min) == "1.50");
		CHECK(m.front().rows() == 95);
		CHECK(m.front().results() == 29);
		REQUIRE(t.results);
		CHECK(t.results->handle == 53);
		CHECK(t.expanded);
		CHECK(t.message == "Search on cooldown");
		m.shortcut(Shortcut::market);
		m.share_links();
		t.deliver(Interest::link, receive(), Clock::now());
		m.transfer_ready(m.market);
		CHECK_FALSE(m.library_visible());
		CHECK(t.draft.base == "Ruby Ring");
		CHECK(t.draft.league == "Standard");
		CHECK_FALSE(t.results);
		CHECK_FALSE(t.fetching());
	}

	TEST_CASE("exchange picker supports disjoint multi-selection and grouping overrides")
	{
		Model m(Workspace{});
		m.toggle_exchange();
		auto& t = m.front().trade_view;
		auto& d = t.draft;
		REQUIRE(d.ungrouped);
		m.search();
		CHECK_FALSE(t.fetching());
		m.pick(Picker::status);
		REQUIRE(t.catalog);
		REQUIRE(t.catalog->choices.size() == 2);
		m.pick(Picker::want);
		trade::Reply choices;
		choices.revision = t.interest(Interest::catalog).revision;
		choices.choices = {{"exalted", "Exalted Orb"}, {"divine", "Divine Orb"}, {"chaos", "Chaos Orb"}};
		t.deliver(Interest::catalog, std::move(choices), Clock::now());
		m.choose(0);
		CHECK(d.want.empty());
		m.choose(1);
		m.choose(2);
		REQUIRE(t.picker == Picker::want);
		CHECK(d.want == std::vector<std::string>{"divine", "chaos"});
		CHECK_FALSE(d.ungrouped);
		m.choose(1);
		CHECK(d.ungrouped);
		m.back();
		m.group_by_seller();
		m.swap_currencies();
		CHECK_FALSE(d.ungrouped);
		CHECK(d.want.front() == "exalted");
		m.pick(Picker::have);
		m.clear_side();
		CHECK(d.have.empty());
		CHECK_FALSE(d.ungrouped);
		m.back();
		m.search();
		CHECK_FALSE(t.fetching());
	}

	TEST_CASE("flat Evaluate favorites keep selected condition meanings and unrestricted rarity on replay")
	{
		PlayerDirectory profile;
		std::ofstream(profile.root / "market.json") << R"([
			{"name":"Craftable","base_type":"Gold Ring","category":"accessory.ring",
			 "text":"Item Class: Rings\nRarity: Rare\nStorm Circle\nGold Ring","match_base":true,
			 "rarity":null,"status":"securable","conditions":["modifiable"],"filters":{},"level":{}},
			{"name":"Unknown roll","base_type":"Gold Ring","category":"accessory.ring",
			 "text":"Item Class: Rings\nRarity: Rare\nGold Ring\n--------\nUnidentified\nTwice Corrupted",
			 "rarity":"rare","conditions":["identified","twice_corrupted"],"filters":{},"level":{}},
			{"name":"Unsupported","text":"item","conditions":["unknown"],"filters":{},"level":{}}
		])";
		Model m(Workspace::open(profile.root));
		REQUIRE(m.files.market.entries.size() == 3);
		m.files.settings.league = "Current";
		m.show_market();
		auto& t = m.market.trade_view;
		auto inspect = [&](unsigned index, SearchMode mode, std::vector<std::string> conditions)
		{
			m.load_search(index, mode);
			REQUIRE(t.busy(Interest::item));
			CHECK_FALSE(t.fetching());
			trade::Reply r;
			r.revision = t.interest(Interest::item).revision;
			auto& item = r.item.emplace();
			item.base = "Gold Ring";
			item.category = "accessory.ring";
			item.rarity = "Rare";
			item.conditions = std::move(conditions);
			item.automatic = true;
			t.deliver(Interest::item, std::move(r), Clock::now());
		};
		SUBCASE("run uses the current league and does not narrow Any back to Rare")
		{
			inspect(0, SearchMode::run, {"Modifiable"});
			REQUIRE(t.busy(Interest::search));
			auto& d = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(d.league == "Current");
			CHECK(d.rarity == "any");
			CHECK(d.conditions == std::vector<std::string>{"Modifiable"});
		}
		SUBCASE("live retains identified=false and twice corrupted after reinspection")
		{
			inspect(1, SearchMode::live, {"Twice Corrupted", "Unidentified"});
			REQUIRE(t.busy(Interest::search));
			auto& d = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(d.rarity == "rare");
			CHECK(d.conditions == (std::vector<std::string>{"Unidentified", "Twice Corrupted"}));
		}
		SUBCASE("opening for editing does not run an automatic search")
		{
			inspect(0, SearchMode::edit, {"Modifiable"});
			REQUIRE(t.item);
			CHECK(t.draft.rarity == "any");
			CHECK_FALSE(t.fetching());
		}
		SUBCASE("a changed condition never widens a replay")
		{
			inspect(0, SearchMode::live, {"Corrupted"});
			CHECK_FALSE(t.message.empty());
			CHECK_FALSE(t.fetching());
			CHECK_FALSE(t.live_result);
		}
		SUBCASE("an untranslatable condition leaves the original favorite unavailable")
		{
			m.load_search(2, SearchMode::run);
			CHECK(m.library_visible());
			CHECK_FALSE(m.status.empty());
			CHECK_FALSE(t.busy(Interest::item));
			CHECK_FALSE(t.fetching());
		}
	}

	TEST_CASE("flat currency Evaluate stock survives rename and reopen into an Exchange search request")
	{
		PlayerDirectory profile;
		std::ofstream(profile.root / "market.json") << R"([{
			"name":"Orbs","base_type":"Divine Orb","category":null,"exchange_id":"divine",
			"text":"Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 5/10",
			"currency":"exalted","match_base":true,"status":"online","rarity":"currency","sort":"price",
			"filters":{"stock":{"enabled":true,"min":"3","max":"7"}},"conditions":[],"level":{}
		}])";
		auto files = Workspace::open(profile.root);
		REQUIRE(files.market.entries.size() == 1);
		files.market.entries.front().name = "Lots";
		REQUIRE(files.save(Document::market));
		Model m(Workspace::open(profile.root));
		REQUIRE(m.files.market.entries.size() == 1);
		CHECK(m.files.market.entries.front().name == "Lots");
		m.show_market();
		m.load_search(0, SearchMode::run);
		auto& t = m.market.trade_view;
		REQUIRE(t.busy(Interest::item));
		trade::Reply reply;
		reply.revision = t.interest(Interest::item).revision;
		auto& item = reply.item.emplace();
		item.base = "Divine Orb";
		item.instrument = "divine";
		item.rarity = "Currency";
		auto& stock = item.modifiers.emplace_back();
		stock.id = "property.stock";
		stock.value = 5;
		stock.resolution = "resolved";
		t.deliver(Interest::item, std::move(reply), Clock::now());
		REQUIRE(t.exchange);
		REQUIRE(t.busy(Interest::search));
		auto& d = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
		CHECK(d.currency == "exalted");
		CHECK(d.groups.empty());
		CHECK(d.stock.min == 3);
		CHECK(d.stock.max == 7);
	}

	TEST_CASE("Any in the Evaluate menu matches the toggle without changing finder semantics")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		auto& t = m.primary.trade_view;
		t.item.emplace().rarity = "Rare";
		t.draft.copied_item = "Rare ring";
		t.options = {{"", "Any", "rarity", {}, false, {}}, {"magic", "Magic", "rarity", {}, false, {}}};
		m.pick(Picker::rarity);
		m.choose(0);
		m.search();
		REQUIRE(t.busy(Interest::search));
		CHECK(std::get<trade::Search>(*t.interest(Interest::search).request).draft.rarity == "any");
		m.toggle_rarity();
		CHECK(t.draft.rarity.empty());
		m.toggle_rarity();
		CHECK(t.draft.rarity == "any");
		m.pick(Picker::rarity);
		m.choose(1);
		CHECK(t.draft.rarity == "magic");
		m.open(Panel::market);
		auto& finder = m.market.trade_view;
		finder.options = t.options;
		finder.draft.rarity = "rare";
		m.pick(Picker::rarity);
		m.choose(0);
		CHECK(finder.draft.rarity.empty());
	}

	TEST_CASE("a saved Evaluate item is rechecked in its own Market window before edit, run or live")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		auto& original = m.primary.trade_view;
		original.item.emplace().base = "Sapphire Ring";
		original.draft.league = "Current";
		original.results.emplace().handle = 7;
		trade::Draft saved;
		saved.league = "Previous";
		saved.copied_item = "Item Class: Rings\nRarity: Rare\nStorm Circle\nGold Ring";
		saved.level.min = 64;
		saved.groups.push_back({"and", {{"explicit.life", {42, {}}, {}, false}}, {}});
		m.files.market.entries.push_back(
			{"Rings", "", "sky-blue", saved, {}, SavedItem{"Gold Ring", "ring", {}, ProfileId{Profile::broad}}});
		m.saved_searches();
		auto& t = m.market.trade_view;
		auto load = [&](SearchMode mode)
		{
			m.load_search(0, mode);
			REQUIRE(m.market.evaluation());
			REQUIRE(m.market.panel == Panel::market);
			CHECK_FALSE(t.fetching());
			CHECK_FALSE(m.has_filters());
			REQUIRE(t.busy(Interest::item));
			auto& inspect = std::get<trade::Inspect>(*t.interest(Interest::item).request);
			CHECK(inspect.wait_for_details);
			CHECK(inspect.league == "Current");
			CHECK(inspect.text == saved.copied_item);
			trade::Reply r;
			r.revision = t.interest(Interest::item).revision;
			auto& item = r.item.emplace();
			item.base = "Gold Ring";
			item.level = 82;
			item.category = "ring";
			item.rarity = "Rare";
			item.automatic = true;
			auto& mod = item.modifiers.emplace_back();
			mod.resolution = "resolved";
			mod.id = "explicit.life";
			mod.all_mods.min = 82;
			return r;
		};
		auto now = Clock::now();
		SUBCASE("edit does not trigger the default automatic search or replace the saved bounds")
		{
			t.deliver(Interest::item, load(SearchMode::edit), now);
			REQUIRE(t.item);
			CHECK_FALSE(t.fetching());
			CHECK(m.has_filters());
			CHECK(t.profile == ProfileId{Profile::broad});
			REQUIRE(t.filter("explicit.life"));
			CHECK(t.filter("explicit.life")->bounds.min == 42);
			m.market.rows.jump(47, 100);
			m.market.fields.try_emplace(level_min, "064");
			m.pick(Picker::status);
			REQUIRE(m.item_menu());
			m.back();
			CHECK(m.text(level_min) == "064");
			CHECK(m.market.rows() == 47);
			m.share_search(0);
			CHECK_FALSE(t.busy(Interest::link));
		}
		SUBCASE("run retires the previous inspection and submits only the resolved item")
		{
			auto old = load(SearchMode::edit);
			m.saved_searches();
			auto current = load(SearchMode::run);
			t.deliver(Interest::item, std::move(old), now);
			CHECK_FALSE(t.item);
			t.deliver(Interest::item, std::move(current), now);
			REQUIRE(t.busy(Interest::search));
			auto& query = std::get<trade::Search>(*t.interest(Interest::search).request);
			CHECK_FALSE(query.automatic);
			CHECK(query.draft.league == "Current");
			CHECK(query.draft.level.min == 64);
			REQUIRE(query.draft.groups.size() == 1);
			REQUIRE(query.draft.groups.front().filters.size() == 1);
			CHECK(query.draft.groups.front().filters.front().bounds.min == 42);
		}
		SUBCASE("live carries the favorite through inspection to the server-issued search")
		{
			t.deliver(Interest::item, load(SearchMode::live), now);
			REQUIRE(t.busy(Interest::search));
			CHECK_FALSE(t.live_result);
			trade::Reply reply;
			reply.revision = t.interest(Interest::search).revision;
			reply.search_id = "result";
			reply.url = "https://pathofexile2.com/trade/search/poe2/Current/result";
			t.deliver(Interest::search, std::move(reply), now);
			REQUIRE(t.live_result);
			CHECK(t.live_result->search.name == "Rings");
			CHECK(t.live_result->search.color == "sky-blue");
		}
		SUBCASE("catalog changes cannot silently broaden the search")
		{
			auto response = load(SearchMode::run);
			auto& item = *response.item;
			SUBCASE("changed base")
			{
				item.base = "Sapphire Ring";
			}
			SUBCASE("changed category")
			{
				item.category = "amulet";
			}
			SUBCASE("unavailable filter")
			{
				item.modifiers.clear();
			}
			SUBCASE("ambiguous filter")
			{
				item.modifiers.push_back(item.modifiers.front());
			}
			SUBCASE("requires a variant")
			{
				item.variants = {"Andvarius"};
			}
			SUBCASE("unavailable catalog")
			{
				response.status = "catalog_unavailable";
			}
			t.deliver(Interest::item, std::move(response), now);
			CHECK_FALSE(t.message.empty());
			m.search();
			CHECK_FALSE(t.fetching());
			CHECK_FALSE(m.has_filters());
		}
		REQUIRE(original.item);
		CHECK(original.item->base == "Sapphire Ring");
		REQUIRE(original.results);
		CHECK(original.results->handle == 7);
	}

	TEST_CASE("a successful empty replacement page waits for quota without publishing or spinning")
	{
		using namespace std::chrono_literals;
		Trade t;
		TradePort port;
		auto now = Clock::now();
		t.results.emplace().listings.emplace_back().id = "previous";
		auto batch = t.publication;
		t.sort("price", now);
		trade::Reply search;
		search.revision = t.interest(Interest::search).revision;
		search.handle = 15;
		search.search_id = "current";
		search.next = 0;
		t.deliver(Interest::search, std::move(search), now);
		trade::Reply removed;
		removed.revision = t.interest(Interest::page).revision;
		removed.handle = 15;
		removed.search_id = "current";
		removed.next = 10;
		removed.retry_ms = 1500;
		removed.budget_observed_ns =
			std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		t.deliver(Interest::page, std::move(removed), now);
		CHECK(t.fetching());
		REQUIRE(t.results);
		CHECK(t.publication == batch);
		REQUIRE(t.results->listings.size() == 1);
		CHECK(t.results->listings[0].id == "previous");
		CHECK_FALSE(port.advance(t, now + 500ms));
		retinue::session::Poll poll;
		std::optional<Time> until;
		port.watch(t, poll, until, now + 500ms);
		CHECK(until == now + 1500ms);
		auto& pending = t.interest(Interest::page);
		REQUIRE(pending.request);
		CHECK(std::get<trade::Page>(*pending.request).offset == 10);
		auto next = [revision = pending.revision]
		{
			trade::Reply page;
			page.revision = revision;
			page.search_id = "current";
			page.handle = 15;
			page.listings.emplace_back().id = "replacement";
			return page;
		};
		SUBCASE("the matching page publishes once")
		{
			t.deliver(Interest::page, next(), now + 1500ms);
			REQUIRE(t.results);
			REQUIRE(t.results->listings.size() == 1);
			CHECK(t.results->listings[0].id == "replacement");
			CHECK(t.publication == batch + 1);
		}
		SUBCASE("changing criteria cancels a deferred page")
		{
			t.changed();
			until.reset();
			port.watch(t, poll, until, now + 900ms);
			CHECK_FALSE(until);
			t.deliver(Interest::page, next(), now + 1500ms);
			CHECK_FALSE(t.results);
			CHECK_FALSE(t.fetching());
		}
	}

	TEST_CASE("saved Live registers the server result, not the draft link or a paged response")
	{
		Model m(Workspace{});
		trade::Draft d;
		d.base = "Gold Ring";
		m.files.market.entries.push_back({"Rings", "", "sky-blue", d, {}});
		m.open(Panel::market);
		REQUIRE(m.library_visible());
		m.load_search(0, SearchMode::live);
		auto& t = m.front().trade_view;
		REQUIRE(t.fetching());
		CHECK_FALSE(t.busy(Interest::link));
		auto reply = [&]
		{
			trade::Reply result;
			result.search_id = "abc";
			result.url = "https://www.pathofexile.com/trade2/search/poe2/Standard/abc";
			result.revision = t.interest(Interest::search).revision;
			result.handle = 42;
			result.next = 0;
			return result;
		};
		auto old = reply();
		t.changed();
		t.deliver(Interest::search, old, Clock::now());
		m.transfer_ready(m.market);
		CHECK(m.browse.empty());
		CHECK(m.interests.keys.empty());
		m.saved_searches();
		m.load_search(0, SearchMode::live);
		t.deliver(Interest::search, old, Clock::now());
		CHECK_FALSE(t.live_result);
		t.deliver(Interest::search, reply(), Clock::now());
		m.transfer_ready(m.market);
		CHECK(t.busy(Interest::page));
		CHECK(m.browse == "https://pathofexile2.com/trade/search/poe2/Standard/abc/live");
		REQUIRE(m.interests.keys.size() == 1);
		auto& key = m.interests.keys.front();
		CHECK(m.interests.labels.at(key).name == "Rings");
		CHECK(m.interests.labels.at(key).color == "sky-blue");
		CHECK_FALSE(m.alerts_enabled());
		m.browse.clear();
		m.share_search(0);
		trade::Reply link;
		link.url = "https://www.pathofexile.com/trade2/search/poe2/Standard/encodedDraft";
		link.revision = t.interest(Interest::link).revision;
		m.open(Panel::evaluate);
		t.deliver(Interest::link, std::move(link), Clock::now());
		m.transfer_ready(m.market);
		CHECK(m.foreground == Pane::primary);
		CHECK(m.copy.ends_with("/encodedDraft"));
		CHECK(m.browse.empty());
		CHECK(m.interests.keys.size() == 1);
	}

	TEST_CASE("notices are opt-in, scoped to the subscription, counted once and expire even with no panel")
	{
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		auto now = Clock::now();
		p.model.update(
			[](Model& m)
			{
				m.interests.remember("k", {"Rings", "mint-green"});
				return true;
			});
		retinue::service::LiveSearches update{{1, 1}, true, false, {{"k", 2}, {"other", 9}}};
		CHECK_FALSE(p.alert(update, now));
		CHECK(p.notices().empty());
		p.model.update(
			[](Model& m)
			{
				m.files.settings.alerts = "silent";
				return true;
			});
		CHECK_FALSE(p.alert(update, now));
		CHECK(p.notices().empty());
		++update.cursor.revision;
		CHECK_FALSE(p.alert(update, now));
		REQUIRE(p.notices().size() == 1);
		CHECK(p.notices().front().count == 2);
		CHECK_FALSE(p.alert(update, now + 20ms));
		CHECK(p.notices().front().until == now + 5s);
		p.model.update(
			[](Model& m)
			{
				m.files.settings.alerts = "sound";
				return true;
			});
		++update.cursor.revision;
		CHECK(p.alert(update, now + 50ms));
		++update.cursor.revision;
		CHECK_FALSE(p.alert(update, now + 500ms));
		CHECK(p.notices().front().count == 6);
		CHECK_FALSE(p.alert(update, now + 5500ms));
		CHECK(p.notices().empty());
		++update.cursor.revision;
		CHECK(p.alert(update, now + 6s));
		update.gap = true;
		CHECK_FALSE(p.alert(update, now + 6s));
		CHECK(p.notices().empty());
		p.model.update(
			[](Model& m)
			{
				m.sounds.enqueue(Cue::listing);
				m.sounds.enqueue(Cue::request);
				m.stop_alerts();
				CHECK(m.interests.keys.empty());
				auto remaining = m.sounds.take(m.files.settings);
				REQUIRE(remaining);
				CHECK(remaining->cue == Cue::request);
				CHECK(m.sounds.empty());
				return true;
			});
		p.clear();
		CHECK(p.model->interests.keys.empty());
	}

	TEST_CASE("a replacement confirmation belongs to the original pane and its unchanged filters")
	{
		Model m(Workspace{});
		m.open(Panel::evaluate);
		m.primary.trade_view.item.emplace().base = "Gold Ring";
		m.primary.trade_view.draft.copied_item = "Gold Ring";
		m.open(Panel::market);
		m.market.trade_view.draft.base = "Ruby Ring";
		trade::Draft saved;
		saved.base = "Sapphire Ring";
		m.files.market.entries.push_back({"Original", "", "", saved, {}});
		auto arm = [&](Panel panel)
		{
			m.activate(panel);
			m.saved_searches();
			m.edit_search(0);
			m.editors(save_name).try_emplace(save_name, "Original");
			m.replace_search();
			REQUIRE(m.replacing_search());
			CHECK_FALSE(m.pending_library);
			m.activate(panel);
		};
		SUBCASE("close Evaluate while Market has different valid filters")
		{
			arm(Panel::evaluate);
			m.close_window();
		}
		SUBCASE("close Market with Evaluate still open")
		{
			arm(Panel::market);
			m.close_window();
		}
		SUBCASE("edit the still-open owner")
		{
			arm(Panel::market);
			m.group_by_seller();
		}
		SUBCASE("a result-preserving sort also changes saved criteria")
		{
			m.market.trade_view.results.emplace().handle = 71;
			arm(Panel::market);
			m.sort_by("indexed");
		}
		SUBCASE("raising an unrelated peer does not retarget the confirmation")
		{
			arm(Panel::market);
			m.activate(Panel::evaluate);
			m.activate(Panel::library);
			REQUIRE(m.replacing_search());
			m.replace_search();
			REQUIRE(m.pending_library);
			REQUIRE(m.pending_library->entries.front().draft);
			CHECK(m.pending_library->entries.front().draft->base == "Ruby Ring");
			return;
		}
		m.activate(Panel::library);
		REQUIRE_FALSE(m.replacing_search());
		m.replace_search();
		CHECK_FALSE(m.pending_library);
		CHECK_FALSE(m.save);
		CHECK(m.files.market.entries.front().draft->base == "Sapphire Ring");
	}

	TEST_CASE("editing a filtered row preserves the draft through folder selection and requires separate confirmations")
	{
		Model m(Workspace{});
		trade::Draft original;
		original.base = "Gold Ring";
		auto& lib = m.files.market;
		lib.folders = {"Jewels", "Endgame"};
		lib.entries.push_back({"First", "", "", original, 0});
		lib.entries.push_back({"Second", "Jewels", "mint-green", original, 1});
		m.open(Panel::market);
		m.front().trade_view.draft.base = "Ruby Ring";
		m.show_folders();
		m.choose_folder(1);
		CHECK(m.folder == "Jewels");
		m.edit_search(1);
		m.editors(save_name).try_emplace(save_name, "New name");
		m.show_folders();
		m.choose_folder(2);
		REQUIRE(m.market_page == MarketPage::edit);
		CHECK(m.editor.name == "New name");
		CHECK(m.editor.destination == "Endgame");
		m.back();
		CHECK(lib.entries[1].folder == "Jewels");
		CHECK_FALSE(m.pending_library);
		m.edit_search(1);
		m.editors(save_name).try_emplace(save_name, "New name");
		m.show_folders();
		m.unfiled();
		m.editors(save_name).try_emplace(save_name, m.editor.name);
		m.delete_search();
		m.replace_search();
		CHECK_FALSE(m.pending_library);
		m.replace_search();
		REQUIRE(m.save == Document::market);
		REQUIRE(m.pending_library);
		auto& candidate = m.pending_library->entries;
		REQUIRE(candidate.size() == 2);
		CHECK(candidate[0].name == "First");
		CHECK(candidate[1].name == "New name");
		CHECK(candidate[1].color == "mint-green");
		CHECK(candidate[1].folder.empty());
		CHECK_FALSE(candidate[1].original);
		REQUIRE(candidate[1].draft);
		CHECK(candidate[1].draft->base == "Ruby Ring");
		CHECK(lib.entries[1].name == "Second");
	}

	TEST_CASE("a library save publishes only after replacement succeeds, including a conflicting writer")
	{
		using namespace retinue;
		PlayerDirectory profile;
		compute::Executor pool(2);
		auto workspace = Workspace::open(profile.root);
		workspace.settings.tips.reset();
		Panels p(std::move(workspace));
		p.shortcut(Shortcut::market);
		p.action (&Model::saved_searches)();
		p.action (&Model::show_folders)();
		p.action(&Model::edit_folder, 0)();
		p.field(folder_name).set("First");
		p.action (&Model::save_folder)();
		REQUIRE(p.model->save == Document::market);
		CHECK(p.model->files.market.folders.empty());
		p.advance(pool, Clock::now());
		p.drag(Panel::library).finish(ui::DragValue{{100, 50}, {102, 60}, {150, 85}});
		finish_save(p, pool);
		finish_save(p, pool);
		REQUIRE_FALSE(p.model->saving);
		REQUIRE(p.model->files.market.folders.size() == 1);
		CHECK(p.model->files.market.folders[0] == "First");
		auto other = Workspace::open(profile.root);
		REQUIRE(other.settings.windows.contains(Panel::market));
		CHECK(other.settings.windows.at(Panel::market) == (std::array{148., 75.}));
		other.market.folders.push_back("External");
		REQUIRE(other.save(Document::market));
		p.action (&Model::show_folders)();
		p.action(&Model::edit_folder, 1)();
		p.field(folder_name).set("Renamed");
		p.action (&Model::save_folder)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE_FALSE(p.model->saving);
		CHECK_FALSE(p.model->status.empty());
		CHECK(p.model->market_page == MarketPage::folder_edit);
		CHECK(p.model->text(folder_name) == "Renamed");
		CHECK(p.model->folder == "First");
		REQUIRE(p.model->files.market.folders.size() == 1);
		CHECK(p.model->files.market.folders.front() == "First");
		auto fresh = Workspace::open(profile.root);
		REQUIRE(fresh.market.folders.size() == 2);
		CHECK(fresh.market.folders.back() == "External");
	}

	TEST_CASE("failed Market commits retain the submitted editor or preview until a successful retry")
	{
		PlayerDirectory profile;
		auto path = profile.root / "market.json";
		constexpr auto original = R"({"folders":["Gear"],"entries":[{"name":"Old","item":{"base":"Gold Ring"}}]})";
		std::ofstream(path) << original;
		auto files = Workspace::open(profile.root);
		files.settings.tips.reset();
		retinue::compute::Executor pool(2);
		Panels p(std::move(files));
		p.shortcut(Shortcut::market);
		p.action (&Model::new_search)();
		p.model.update(
			[](Model& m)
			{
				m.market.trade_view.draft.base = "Ruby Ring";
				return true;
			});
		p.action (&Model::saved_searches)();
		std::ofstream(path) << "[]";
		auto conflict = [&]
		{
			REQUIRE(p.model->save == Document::market);
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			CHECK_FALSE(p.model->status.empty());
			CHECK_FALSE(p.model->editor.committing);
			REQUIRE(p.model->files.market.entries.size() == 1);
			CHECK(p.model->files.market.entries.front().name == "Old");
			CHECK_FALSE(p.model->folder);
			std::ofstream(path) << original;
		};
		SUBCASE("retry a confirmed replacement without losing the name or destination")
		{
			p.action(&Model::edit_search, 0)();
			p.field(save_name).set("Renamed");
			p.action (&Model::show_folders)();
			p.action(&Model::choose_folder, 1)();
			p.field(save_name, p.model->editor.name);
			p.action (&Model::replace_search)();
			p.action (&Model::replace_search)();
			conflict();
			CHECK(p.model->market_page == MarketPage::edit);
			CHECK(p.model->text(save_name) == "Renamed");
			CHECK(p.model->editor.destination == "Gear");
			p.action (&Model::replace_search)();
			CHECK_FALSE(p.model->save);
			p.action (&Model::replace_search)();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			CHECK(p.model->market_page == MarketPage::saved);
			auto saved = Workspace::open(profile.root);
			REQUIRE(saved.market.entries.size() == 1);
			auto& row = saved.market.entries.front();
			CHECK(row.name == "Renamed");
			CHECK(row.folder == "Gear");
			REQUIRE(row.draft);
			CHECK(row.draft->base == "Ruby Ring");
		}
		SUBCASE("retry the same import once, selecting its folder only after success")
		{
			p.action (&Model::share_links)();
			p.model.update(
				[](Model& m)
				{
					m.library_source().trade_view.preview = {{"Gear", "", {}, {}}, {"Rings", "", 0, {}}};
					return true;
				});
			p.action (&Model::accept_search)();
			conflict();
			CHECK(p.model->market_page == MarketPage::links);
			CHECK(p.model->library_source().trade_view.preview.size() == 2);
			p.action (&Model::accept_search)();
			p.advance(pool, Clock::now());
			CHECK_FALSE(p.model->folder);
			finish_save(p, pool);
			CHECK(p.model->market_page == MarketPage::saved);
			CHECK(p.model->folder == "Gear (2)");
			CHECK(p.model->library_source().trade_view.preview.empty());
			auto saved = Workspace::open(profile.root);
			CHECK(saved.market.folders.size() == 3);
			CHECK(saved.market.path("Rings") == "Gear (2) / Rings");
		}
		SUBCASE("dismissal while retrying a new favorite never reopens the editor")
		{
			p.action (&Model::save_search)();
			p.field(save_name).set("New");
			p.action (&Model::commit_search)();
			conflict();
			CHECK(p.model->text(save_name) == "New");
			p.action (&Model::commit_search)();
			p.advance(pool, Clock::now());
			p.action (&Model::dismiss_library)();
			finish_save(p, pool);
			CHECK_FALSE(p.model->library_visible());
			CHECK(Workspace::open(profile.root).market.entries.size() == 2);
		}
	}

	TEST_CASE("folder import previews are cancellable and nested names are remapped on acceptance")
	{
		Model m(Workspace{});
		m.files.market.folders = {"Gear"};
		m.open(Panel::market);
		m.share_links();
		m.editors(import_text).try_emplace(import_text, "exile-market:code");
		m.import_search();
		auto& t = m.front().trade_view;
		auto reply = [&]
		{
			trade::Reply result;
			result.revision = t.interest(Interest::share).revision;
			result.preview = {{"Gear", "sky-blue", {}, {}}, {"Jewels", "", 0, {}}};
			return result;
		};
		auto late = reply();
		m.back();
		t.deliver(Interest::share, std::move(late), Clock::now());
		CHECK(t.preview.empty());
		m.share_links();
		m.editors(import_text).try_emplace(import_text, "exile-market:code");
		m.import_search();
		t.deliver(Interest::share, reply(), Clock::now());
		REQUIRE(t.preview.size() == 2);
		CHECK(m.files.market.folders.size() == 1);
		m.accept_search();
		REQUIRE(m.pending_library);
		CHECK(m.pending_library->path("Jewels") == "Gear (2) / Jewels");
		CHECK(m.pending_library->colors.at("Gear (2)") == "sky-blue");
	}

	TEST_CASE("the HUD inherits artwork before the first corner button or tutorial is built")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.banner.set({.corner = true});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 720);
		compute::Executor pool(2);
		ui::Layout frame;
		auto solve = [&]
		{
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {1280, 720}, art->fonts, frame);
			frame = test::take(test::run(pool, std::move(graph), layout).second.get());
		};
		solve();
		auto corner = frame->hit({1250, 30});
		REQUIRE(corner);
		REQUIRE(tree.activate(*corner));
		CHECK(p.model->top() == Panel::settings);
		p.banner.set({});
		solve();
		CHECK(frame->hit({1258, 21}));
		CHECK_FALSE(frame->hit({640, 50}));
		p.shortcut(Shortcut::hud);
		CHECK(p.model->front().panel == Panel::hidden);
		p.banner.set({.corner = true});
		solve();
		CHECK(frame->hit({1250, 30}));
		p.banner.set({});
		p.model.update(
			[](Model& m)
			{
				m.tutorial.active = Tip::inventory;
				return true;
			});
		solve();
		CHECK_FALSE(frame->hit({1250, 30}));
		CHECK_FALSE(tree.pending());
	}

	TEST_CASE("a returning game HUD animates without retaining a dead button or a fullscreen buffer")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		p.banner.set({.corner = true,
			.line = {},
			.experience = "0 XP/h",
			.mini = Hud::Mini{.rows = {{"Session", "1:05:10"}, {"Net XP", "+15000"}}}});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 720, true);
		compute::Executor pool(2);
		ui::Presentation visible;
		auto advance = [&](std::chrono::milliseconds at, bool reduced = false)
		{
			compute::Graph graph;
			auto task = ui::arrange(graph, test::take(tree.update()), {1280, 720}, art->fonts, visible.destination);
			auto layout = test::take(test::run(pool, std::move(graph), task).second.get());
			visible = test::take(ui::sample(visible, layout, {.time = ui::Time{} + at, .reduced_motion = reduced}));
		};
		advance(0ms);
		REQUIRE(visible.interval);
		CHECK_FALSE(visible.visible->hit({1250, 30}));
		advance(150ms);
		REQUIRE(visible.visible->hit({1250, 30}));
		CHECK_FALSE(visible.visible->hit({1170, 55}));
		CHECK_FALSE(visible.interval);
		p.banner.set({});
		advance(151ms);
		REQUIRE(visible.interval);
		CHECK_FALSE(visible.visible->hit({1250, 30}));
		advance(220ms);
		CHECK_FALSE(visible.visible->ink->bounds().empty());
		p.banner.set({.corner = true});
		advance(225ms);
		CHECK(visible.interval);
		advance(400ms);
		CHECK_FALSE(visible.interval);
		CHECK(visible.visible->hit({1250, 30}));
		p.banner.set({});
		advance(410ms, true);
		CHECK_FALSE(visible.interval);
		CHECK_FALSE(visible.visible->hit({1250, 30}));
	}

	TEST_CASE("a missed item fades away without retaining pointer input or an idle deadline")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		auto now = Clock::now();
		p.shortcut(Shortcut::evaluate);
		p.model.update(
			[&](Model& m)
			{
				m.copied({}, now);
				return true;
			});
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 720);
		compute::Executor pool(2);
		ui::Presentation visible;
		auto draw = [&](std::chrono::milliseconds elapsed)
		{
			compute::Graph graph;
			auto task = ui::arrange(graph, test::take(tree.update()), {1280, 720}, art->fonts, visible.destination);
			auto layout = test::take(test::run(pool, std::move(graph), task).second.get());
			visible = test::take(ui::sample(visible, layout, {.time = now + elapsed}));
			CHECK_FALSE(visible.visible->hit({640, 60}));
		};
		draw(0ms);
		CHECK_FALSE(visible.visible->ink->bounds().empty());
		p.advance(pool, now + 2s);
		draw(2000ms);
		REQUIRE(visible.interval);
		draw(2090ms);
		CHECK_FALSE(visible.visible->ink->bounds().empty());
		draw(2180ms);
		CHECK_FALSE(visible.interval);
		CHECK(visible.visible->ink->bounds().empty());
		CHECK_FALSE(tree.deadline());
	}

	TEST_CASE("inactive panels have no UI timer and switching panels leaves no stale subtree")
	{
		Panels p(Workspace{});
		auto tree = overlay(p, test::take(open_art(TEST_ART "/poe2")), 1280, 720);
		test::take(tree.update());
		for (auto key : {Shortcut::market, Shortcut::notes, Shortcut::hud, Shortcut::commands, Shortcut::close})
		{
			p.shortcut(key);
			REQUIRE(tree.pending());
			test::take(tree.update());
			CHECK_FALSE(tree.pending());
			CHECK_FALSE(tree.deadline());
		}
		REQUIRE(p.model->top() == Panel::settings);
		p.action(&Model::settings_screen, SettingsPage::session)();
		p.recap.set({{1, 2}, retinue::service::ExileProgress{}, 123});
		test::take(tree.update());
		CHECK(tree.deadline().has_value());
		p.shortcut(Shortcut::close);
		test::take(tree.update());
		CHECK_FALSE(tree.deadline());
	}

	TEST_CASE("presets rebind only after disk acceptance, including a search added after a command")
	{
		using namespace retinue;
		using namespace std::chrono_literals;
		auto pattern = (std::filesystem::temp_directory_path() / "retinue-presets-XXXXXX").string();
		REQUIRE(::mkdtemp(pattern.data()));
		struct Temp
		{
			std::filesystem::path root;
			~Temp()
			{
				std::error_code ec;
				std::filesystem::remove_all(root, ec);
			}
		} temp{pattern};
		compute::Executor pool(2);
		Panels p(Workspace::open(temp.root));
		auto drain = [&]
		{
			p.advance(pool, Clock::now());
			REQUIRE(p.model->saving);
			session::Poll poll;
			std::optional<Time> until = Clock::now() + 5s;
			p.watch(poll, until, Clock::now());
			REQUIRE(poll.wait(until));
			p.advance(pool, Clock::now());
			REQUIRE_FALSE(p.model->saving);
		};
		auto add = [&](Panel target, std::string name, std::string text, unsigned key)
		{
			p.action(&Model::open, target)();
			p.action(&Model::edit_preset, unsigned(p.model->files.settings.presets.size()))();
			p.field(command_name).set(name);
			p.field(command).set(text);
			p.action(&Model::bind_preset, key)();
			p.action(&Model::save_preset, false)();
			REQUIRE(p.model->pending_settings);
			drain();
		};
		add(Panel::commands, "Hideout", "/hideout", 10);
		add(Panel::stash, "Jewels", "Jewel", 7);
		auto current = Workspace::open(temp.root);
		REQUIRE(current.settings.presets.size() == 2);
		CHECK(current.settings.presets == p.model->files.settings.presets);
		CHECK(current.settings.presets[0].stash);
		p.shortcut(Shortcut::preset);
		CHECK(p.model->copy == "Jewel");
		current.settings.scale = 1.2;
		REQUIRE(current.save(Document::settings));
		add(Panel::stash, "Boots", "Boots", 5);
		CHECK_FALSE(p.model->status.empty());
		CHECK(p.model->preset->index == 2);
		CHECK_FALSE(p.model->preferences.committing);
		CHECK(p.model->text(command) == "Boots");
		CHECK(p.model->files.settings.presets.size() == 2);
		CHECK(Workspace::open(temp.root).settings.scale == 1.2);
	}

	TEST_CASE("moving a preset keeps its draft private and cannot cross the stash and command boundary")
	{
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto w = Workspace::open(profile.root);
		w.settings.tips.reset();
		w.settings.presets = {
			{"Maps", "Waystone", 0, true}, {"Hideout", "/hideout", 6, false}, {"Party", "/leave", 0, false}};
		REQUIRE(w.save(Document::settings));
		Panels p(std::move(w));
		p.action(&Model::open, Panel::commands)();
		p.action(&Model::edit_preset, 1u)();
		p.field(command_name).set("Town");
		p.field(command).set("/town");
		p.action(&Model::bind_preset, 7u)();
		p.action(&Model::move_entry, EntryList::presets, true)();
		CHECK_FALSE(p.model->save);
		p.action(&Model::move_entry, EntryList::presets, false)();
		CHECK(p.model->preset->index == 1);
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE(p.model->preset->index == 2);
		auto saved = Workspace::open(profile.root).settings.presets;
		REQUIRE(saved.size() == 3);
		CHECK(saved.front().stash);
		CHECK(saved.back().key == 6);
		CHECK(saved.back().value == "/hideout");
		CHECK(p.model->text(command) == "/town");
		CHECK(p.model->preset->key == 7);
		p.action(&Model::move_entry, EntryList::presets, false)();
		CHECK_FALSE(p.model->save);
		p.action(&Model::save_preset, true)();
		CHECK_FALSE(p.model->save);
		REQUIRE(p.model->preset->confirm_remove);
		CHECK_FALSE(p.model->preferences.confirm_remove);
		p.field(command_name).set("Go to town");
		CHECK_FALSE(p.model->preset->confirm_remove);
		p.action(&Model::save_preset, false)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		CHECK_FALSE(p.model->preset);
		saved = Workspace::open(profile.root).settings.presets;
		REQUIRE(saved.size() == 3);
		CHECK(saved.back().key == 7);
		CHECK(saved.back().name == "Go to town");
		CHECK(saved.back().value == "/town");
		CHECK(saved[1].value == "/leave");
	}

	TEST_CASE("only custom replies move and a restored quick reply stays a draft until Save")
	{
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto w = Workspace::open(profile.root);
		w.settings.tips.reset();
		w.settings.replies.entries(ReplyGroup::quick)[0] = "Custom wait";
		w.settings.replies.entries(ReplyGroup::incoming) = {"First", "Second"};
		REQUIRE(w.save(Document::settings));
		Panels p(std::move(w));
		p.action(&Model::open, Panel::settings)();
		p.action(&Model::settings_screen, SettingsPage::replies)();
		p.action(&Model::edit_reply, ReplyGroup::quick, 0u)();
		p.action(&Model::move_entry, EntryList::replies, false)();
		p.action(&Model::save_reply, ReplyChange::restore)();
		Replies const defaults;
		CHECK(p.model->text(reply_text) == defaults.entries(ReplyGroup::quick)[0]);
		CHECK_FALSE(p.model->save);
		p.action(&Model::save_reply, ReplyChange::cancel)();
		CHECK(p.model->files.settings.replies.entries(ReplyGroup::quick)[0] == "Custom wait");
		p.action(&Model::edit_reply, ReplyGroup::incoming, 1u)();
		p.field(reply_text).set("Changed");
		p.action(&Model::move_entry, EntryList::replies, true)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		CHECK(p.model->preferences.reply_row == 0);
		CHECK(p.model->files.settings.replies.entries(ReplyGroup::incoming)[0] == "Second");
		CHECK(p.model->text(reply_text) == "Changed");
		p.action(&Model::save_reply, ReplyChange::save)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		CHECK_FALSE(p.model->preferences.reply_row);
		p.action(&Model::edit_reply, ReplyGroup::incoming, 1u)();
		p.action(&Model::save_reply, ReplyChange::remove)();
		CHECK_FALSE(p.model->save);
		p.action(&Model::save_reply, ReplyChange::remove)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		auto read = Workspace::open(profile.root);
		CHECK(read.settings.replies.entries(ReplyGroup::incoming) == std::vector<std::string>{"Changed"});
	}

	TEST_CASE("a reordered note stays open and cancelling an edit returns to its saved reader")
	{
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto w = Workspace::open(profile.root);
		w.notes = {{"Gear", "G", {"Gear list"}}, {"Maps", "M", {"Atlas"}}};
		REQUIRE(w.save(Document::notes));
		Panels p(std::move(w));
		p.shortcut(Shortcut::notes);
		p.action(&Model::read_note, 0u)();
		p.action(&Model::move_entry, EntryList::notes, false)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE(p.model->editing);
		CHECK(p.model->active == 2);
		CHECK(p.model->editing->title == "Gear");
		p.action(&Model::update_note, NoteEdit::edit)();
		p.field(note_text).set("Draft");
		p.action(&Model::update_note, NoteEdit::preview)();
		p.shortcut(Shortcut::close);
		REQUIRE(p.model->editing);
		CHECK(p.model->content.page == NotePage::edit);
		CHECK(document(*p.model->editing) == "Draft");
		p.action (&Model::back_note)();
		REQUIRE(p.model->editing);
		CHECK(p.model->content.page == NotePage::read);
		CHECK(document(*p.model->editing) == "Gear list");
		p.shortcut(Shortcut::close);
		CHECK_FALSE(p.model->editing);
		auto restored = Workspace::open(profile.root);
		REQUIRE(restored.notes.size() == 2);
		CHECK(restored.notes.front().title == "Maps");
	}

	TEST_CASE("a native text editor hands off window shortcuts after editing and uses committed chords")
	{
		using namespace retinue;
		using session::Key;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (auto shortcut : {Shortcut::evaluate, Shortcut::inspect, Shortcut::market, Shortcut::hud})
		{
			CAPTURE(shortcut);
			Workspace data;
			data.settings.keys[unsigned(Shortcut::evaluate)] = {'p', false, true, true};
			auto chord = shortcut == Shortcut::hud ? session::Chord{0xffc6} : data.settings.keys[unsigned(shortcut)];
			Panels p(std::move(data));
			p.action(&Model::open, Panel::evaluate)();
			p.model.update(
				[](Model& m)
				{
					auto& item = m.primary.trade_view.item.emplace();
					item.base = "Gold Ring";
					item.rarity = "Rare";
					item.level = 82;
					return true;
				});
			auto tree = overlay(p, art, 900, 800);
			ui::Surface surface{{900, 800}};
			auto& input = surface.input();
			session::Controls controls(p);
			controls.attach(&tree);
			compute::Graph graph;
			auto task = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({900, 800})),
				test::take(tree.update()), {900, 800}, art->fonts));
			auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			auto first = input.accepted()->tab({}, false);
			auto field = first;
			while (field && !field->field)
			{
				field = input.accepted()->tab(field->target, false);
				REQUIRE((!field || field->target != first->target));
			}
			REQUIRE(field);
			input.requestFocus(field->target.handler.action);
			controls.presented(input);
			REQUIRE(controls.editor());
			REQUIRE(controls.deliver(input, Key{Key::Code::select_all, 'a', {}, true, false, true}, {}));
			REQUIRE(controls.deliver(input, Key{Key::Code::other, '4', "4", true}, {}));
			REQUIRE(controls.deliver(input, Key{Key::Code::other, 'e', {}, true, false, false, true}, {}));
			Key event{Key::Code::other, chord.shift ? unsigned('P') : chord.symbol, {}, true, chord.shift,
				chord.control, chord.alt, true};
			REQUIRE(controls.deliver(input, event, {}));
			REQUIRE(controls.editor());
			CHECK(controls.editor()->text() == "4");
			CHECK_FALSE(p.model->copying);
			event.repeat = false;
			REQUIRE(controls.deliver(input, event, {}));
			CHECK_FALSE(controls.needs_keyboard(input));
			if (shortcut == Shortcut::market || shortcut == Shortcut::hud)
			{
				CHECK(p.model->library_visible() == (shortcut == Shortcut::market));
				CHECK(p.model->settings_visible() == (shortcut == Shortcut::hud));
				CHECK_FALSE(p.model->copying);
				CHECK(p.model->primary.trade_view.item);
			}
			else
			{
				CHECK(p.model->copying);
				CHECK(p.model->copy_request == 1);
				CHECK(p.model->primary.panel == (shortcut == Shortcut::inspect ? Panel::inspect : Panel::evaluate));
			}
		}
	}

	TEST_CASE("keyboard capture owns reserved keys, releases on blur and waits for durable changes")
	{
		using namespace retinue;
		Panels p(Workspace{});
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::shortcuts)();
		session::Controls controls(p);
		ui::Interaction input;
		std::vector<session::WindowBinding> keys;
		auto press =
			[&](session::Key::Code code, unsigned symbol, bool shift = false, bool control = false, bool alt = false)
		{
			REQUIRE(controls.deliver(input, session::Key{code, symbol, {}, true, shift, control, alt}, {}));
		};
		p.action(&Model::listen, 0)();
		CHECK(controls.needs_keyboard(input));
		p.model->bindings(keys);
		CHECK(keys.empty());
		using enum session::Key::Code;
		press(other, 0xffc6);
		CHECK_FALSE(p.model->status.empty());
		press(other, 'q', false, false, true);
		CHECK(p.capture_keyboard());
		press(other, 'C', false, true);
		CHECK(p.capture_keyboard());
		press(space, 32, true);
		CHECK(p.capture_keyboard());
		press(escape, 0xff1b);
		CHECK_FALSE(p.capture_keyboard());
		CHECK(p.model->settings_page == SettingsPage::shortcuts);
		p.action(&Model::listen, 0)();
		REQUIRE(controls.deliver(input, session::KeyboardFocus{false}, {}));
		CHECK_FALSE(p.capture_keyboard());
		p.action(&Model::listen, 0)();
		press(other, 'J', false, true);
		REQUIRE_FALSE(p.model->pending_settings);
		REQUIRE(p.model->preferences.keys);
		CHECK((*p.model->preferences.keys)[0].symbol == 'j');
		p.action (&Model::save_keys)();
		REQUIRE(p.model->pending_settings);
		CHECK_FALSE(p.capture_keyboard());
		CHECK(p.model->pending_settings->keys[0].symbol == 'j');
		p.model->bindings(keys);
		REQUIRE_FALSE(keys.empty());
		CHECK(keys.front().chord.symbol == 'e');
	}

	TEST_CASE("a custom profile edit follows its identity across reordering and category removal")
	{
		Panels p(Workspace{});
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::profiles)();
		p.action (&Model::add_profile)();
		p.field(profile_name).set("Ring");
		p.field(profile_low).set("-21");
		p.field(profile_high).set("12");
		p.action(&Model::move_profile, true)();
		p.action(&Model::default_for, 0)();
		p.action(&Model::include_category, 0)();
		p.action(&Model::default_for, 1)();
		p.action (&Model::save_profiles)();
		REQUIRE(p.model->pending_settings);
		auto& book = p.model->pending_settings->profiles;
		CHECK(book.rules[3].name == "Ring");
		CHECK(book.rules[3].lower == -21);
		CHECK(book.defaults[0].kind == Profile::quick);
		CHECK(book.defaults[1].kind == Profile::custom);
		CHECK(p.model->files.settings.profiles.rules.size() == 4);
		REQUIRE(p.model->preferences.committing);
		p.model.update(
			[](Model& m)
			{
				m.finish_preferences(false);
				return true;
			});
		CHECK_FALSE(p.model->preferences.committing);
		REQUIRE(p.model->preferences.profiles);
		CHECK(p.model->preferences.profiles->rules[3].name == "Ring");
		p.action(&Model::settings_screen, SettingsPage::warnings)();
		p.model.update(
			[](Model& m)
			{
				m.finish_preferences(true);
				return true;
			});
		CHECK(p.model->settings_page == SettingsPage::warnings);
	}

	TEST_CASE("the client encodes a progress cursor as a one-shot restart, not a watch")
	{
		using namespace retinue::service;
		auto wire = frame(Request{42, RestartExile{{21, 8}}});
		REQUIRE(wire.size() > 4);
		auto op = request(wire.substr(4));
		REQUIRE(op);
		REQUIRE(op->id == 42);
		auto restart = std::get_if<RestartExile>(&op->operation);
		REQUIRE(restart);
		CHECK(restart->observed == (Cursor{21, 8}));
		auto empty = frame(Request{43, RestartExile{}});
		CHECK_FALSE(request(empty.substr(4)));
	}

	TEST_CASE("restart resets only the session ledger and recap, not offer history or the inbox")
	{
		Model m(Workspace{});
		m.open(Panel::settings);
		m.settings_screen(SettingsPage::session);
		m.present({.entries = {Offer{"Ada", "Ring", "2 exalted", "Test", "", ""},
					   Offer{"Oak", "Bow", "", "Test", "", ""}, Offer{"Ash", "Gem", "1 exalted", "Test", "", ""}}});
		REQUIRE(m.offers.size() == 3);
		m.respond(OfferAction::done, m.offers.front().id);
		m.respond(OfferAction::dismiss, m.offers.front().id);
		REQUIRE(m.ledger.count == 1);
		REQUIRE(m.session_trades().size() == 1);
		m.restart_session({8, 2}, true);
		CHECK_FALSE(m.restart);
		m.restart_session({8, 2}, false);
		m.recap_page(RecapPage::trades);
		CHECK(m.ledger_visible());
		m.restart_session({8, 2}, true);
		CHECK_FALSE(m.restart);
		m.restart_session({8, 3}, false);
		m.restart_session({8, 3}, true);
		CHECK(m.restarting);
		CHECK_FALSE(m.completed.empty());
		m.restart_result(false);
		CHECK(m.session_trades().size() == 1);
		CHECK(m.ledger.earned == 2);
		m.restart_session({8, 4}, false);
		m.restart_session({8, 4}, true);
		m.restart_result(true);
		CHECK(m.session_trades().empty());
		CHECK(m.ledger.count == 0);
		REQUIRE(m.completed.size() == 1);
		REQUIRE(m.dismissed.size() == 1);
		REQUIRE(m.offers.size() == 1);
		m.respond(OfferAction::done, m.offers.front().id);
		CHECK(m.completed.size() == 2);
		REQUIRE(m.session_trades().size() == 1);
		CHECK(m.session_trades().front().offer.player == "Ash");
		CHECK(m.ledger.earned == 1);
		m.clear_history();
		CHECK(m.dismissed.empty());
		CHECK(m.completed.empty());
		CHECK(m.session_trades().empty());
		CHECK_FALSE(m.restarting);
	}

	TEST_CASE("XP is independent of the status line and distinguishes warmup, zero gain and missing data")
	{
		Model m(Workspace{});
		m.files.settings.xp = true;
		retinue::service::ExileSession state;
		auto& game = std::get<retinue::poe2::state::Snapshot>(state.latest.emplace().reading);
		game.scene = "in_game";
		auto& player = game.player.emplace();
		player.level = 80;
		player.experience = 100;
		auto& p = state.progress.emplace();
		HudProjection hud;
		auto show = [&]
		{
			return hud.project(m, &game, &state, {}, 0);
		};
		CHECK(show().experience.empty());
		p.session.net_xp = 0;
		CHECK(show().experience == "XP/h  ...");
		p.xp_per_hour = 0;
		CHECK(show().experience == "0 XP/h");
		p.xp_per_hour = 1880000;
		p.eta_seconds = 3601;
		auto visible = hud.project(m, &game, &state, {}, 0, "Status");
		CHECK(visible.line == "Status");
		CHECK(visible.experience == "1.88M XP/h   Level in 1h 01m");
		m.files.settings.mini = true;
		m.open(Panel::evaluate);
		m.shortcut(Shortcut::market);
		m.shortcut(Shortcut::hud);
		CHECK(show().experience == visible.experience);
		REQUIRE(show().mini);
		game.panels["inventory"] = true;
		CHECK(show().experience == visible.experience);
		CHECK_FALSE(show().mini);
		game.panels["stash"] = true;
		CHECK(show().experience == visible.experience);
		game.panels.clear();
		player.life = 0;
		CHECK(show().experience.empty());
		player.life = 1;
		player.level = 100;
		CHECK(show().experience.empty());
	}

	TEST_CASE("Area log enriches the matching visit, never the general HUD or a different character")
	{
		Model m(Workspace{});
		m.files.settings.area_log = true;
		m.files.settings.recap = "full";
		retinue::service::ExileSession state;
		auto& accepted = std::get<retinue::poe2::state::Snapshot>(state.latest.emplace().reading);
		accepted.scene = "in_game";
		accepted.player.emplace().name = "First";
		accepted.area.emplace("The Depths", false, 456);
		auto& visit =
			state.progress.emplace().current.emplace(retinue::service::ExileProgress::Visit{*accepted.area, {}});
		auto local = accepted;
		HudProjection hud;
		auto show = [&](std::uint64_t time = 0)
		{
			return hud.project(m, &local, &state, {}, time, "Status");
		};
		m.present({.entries = {Tile{"Abyss_Hub", 42, 456}}}, {});
		CHECK(show().line == "Status");
		CHECK(show().area_context.empty());
		m.open(Panel::settings);
		m.settings_screen(SettingsPage::session);
		CHECK(show().area_context == "Well of Souls   Lv. 42   /   The Depths");
		CHECK(show(60000).area_context.empty());
		local.player->name = "Other";
		CHECK(show().area_context.empty());
		local = accepted;
		local.area->key = 123;
		CHECK(show().area_context.empty());
		m.present({.entries = {Tile{"ExpeditionLogBook_Atoll", 57, 123}}}, {});
		CHECK(show().area_context.empty());
		accepted = local;
		CHECK(show().area_context.empty());
		visit.area = *local.area;
		CHECK(show().area_context == "Expedition   Lv. 57   /   The Depths");
		m.present({.entries = {Tile{}}}, {});
		CHECK_FALSE(m.tile);
		CHECK(show().area_context.empty());
		m.shortcut(Shortcut::hud);
		REQUIRE_FALSE(m.settings_visible());
		m.present({.entries = {true, Tile{"Other", 57, 123}}}, {});
		REQUIRE(show().report);
		CHECK(show().area_context == "Lv. 57   /   The Depths");
		m.present({.gap = true, .entries = {}}, {});
		CHECK_FALSE(m.tile);
		CHECK(show().area_context.empty());
	}

	TEST_CASE("the observed PoE executable owns log subscriptions, health and recovery")
	{
		using namespace std::chrono_literals;
		PlayerDirectory files;
		auto directory = files.root / "logs";
		auto path = directory / "Client.txt";
		auto append = [&](std::string_view bytes)
		{
			std::ofstream(path, std::ios::app) << bytes;
		};
		retinue::compute::Executor pool(2);
		Client client;
		auto attach = [&](unsigned started)
		{
			retinue::session::Loaded game{{1, started}, (files.root / "PathOfExileSteam.exe").string(), 0, 0, 0};
			client.observe({game, {}}, started);
		};
		auto health = [&]() -> std::optional<bool>
		{
			for (auto& row : client.checks())
				if (row.name == "client_log") return row.passed;
			FAIL("missing client log evidence");
			return {};
		};
		attach(1);
		auto now = Clock::now();
		auto read = [&](Monitor monitor)
		{
			now += 1s;
			auto initial = client.follow(pool, now, monitor);
			REQUIRE_FALSE(initial);
			retinue::session::Poll poll;
			std::optional<Time> until;
			client.watch(poll, until);
			// Only wait for the journal worker. This client has no daemon connection.
			REQUIRE(poll.wait(Clock::now() + 5s));
			auto result = client.follow(pool, now, monitor);
			REQUIRE(result);
			return std::move(*result);
		};
		constexpr auto away = "[INFO Client 1] : AFK mode is now ON. Autoreply \"away\"\r\n";
		constexpr auto back = "[INFO Client 1] : AFK mode is now OFF.\n";
		constexpr auto arrived = "[INFO Client 1] : Oak has joined the area.\n";
		REQUIRE(read({.away = true}).missing);
		CHECK_FALSE(health().has_value());
		REQUIRE(std::filesystem::create_directory(directory));
		SUBCASE("Kakao is a fallback for an absent file, not for a rejected primary")
		{
			auto alternate = directory / "KakaoClient.txt";
			std::ofstream(alternate) << away;
			REQUIRE(read({.trade = true}).entries.empty());
			REQUIRE(health() == true);
			std::ofstream(alternate, std::ios::app)
			    << "2026/01/01 10:20:00 12345 deadbeef [INFO Client 12] @From Oak: Hi, I would like to buy your Gold Ring in Standard\n";
			auto offers = read({.trade = true});
			REQUIRE(offers.entries.size() == 1);
			CHECK(std::get<Offer>(offers.entries.front()).player == "Oak");
			std::filesystem::create_symlink(alternate, path);
			CHECK(read({.trade = true}).missing);
			CHECK(health() == false);
			REQUIRE(std::filesystem::remove(path));
			append(away);
			CHECK(read({.away = true}).entries.empty());
			CHECK(health() == true);
			append(away);
			attach(2);
			CHECK(read({.away = true}).entries.empty());
			append(away);
			CHECK(read({.away = true}).entries.size() == 1);
			CHECK_FALSE(client.follow(pool, now, {}));
			for (auto& row : client.checks()) CHECK(row.name != "client_log");
			return;
		}
		SUBCASE("log changes preserve existing subscriptions and do not replay newly enabled events")
		{
			append(away);
			CHECK(read({.away = true}).entries.empty());
			CHECK(health() == true);
			append(away);
			append(arrived);
			auto start = read({.trade = true, .away = true});
			REQUIRE(start.entries.size() == 1);
			CHECK(std::get<bool>(start.entries[0]));
			append("01 1200 a [DEBUG Client 1] Generating level 35 area \"A1\" with seed 12\n");
			append("01 1201 a [INFO Client 1] Tile hash: 456\n");
			append("[INFO Client 1] : AFK mode is now ");
			CHECK(read({.trade = true, .away = true}).entries.empty());
			append("OFF.\n");
			append(arrived);
			auto retained = read({.trade = true, .away = true, .area = true});
			REQUIRE(retained.entries.size() == 4);
			CHECK(std::get<Tile>(retained.entries[1]).hash == 456);
			CHECK_FALSE(std::get<bool>(retained.entries[2]));
			CHECK(std::get<Presence>(retained.entries[3]).player == "Oak");
			append("[INFO Client 1] : AFK mode is now ");
			CHECK(read({.trade = true}).entries.empty());
			CHECK(read({.trade = true, .away = true}).entries.empty());
			append("OFF.\n");
			append(away);
			auto partial = read({.trade = true, .away = true});
			REQUIRE(partial.entries.size() == 1);
			CHECK(std::get<bool>(partial.entries[0]));
			append(back);
			auto end = read({.away = true});
			REQUIRE(end.entries.size() == 1);
			CHECK_FALSE(std::get<bool>(end.entries[0]));
			std::ofstream(path) << away;
			auto rotated = read({.away = true});
			CHECK(rotated.gap);
			CHECK(rotated.entries.empty());
		}
	}

	TEST_CASE("journal names are bounded in Unicode characters, not bytes")
	{
		Journal journal;
		auto presence = [&](std::string name)
		{
			return journal.parse("[INFO Client 1] : " + name + " has joined the area.", {.trade = true});
		};
		std::string name;
		for (unsigned i = 0; i < 48; ++i) name += "\xD0\x87";
		auto seen = presence(name);
		REQUIRE(seen);
		CHECK(std::get<Presence>(*seen).player == name);
		CHECK_FALSE(presence(name + "a"));
		CHECK_FALSE(presence("bad name"));
		CHECK_FALSE(presence("broken\xD0"));
	}

	TEST_CASE("AFK reports are independent peers; returning only closes the temporary Mini")
	{
		using namespace std::chrono_literals;
		Model m(Workspace{});
		auto& s = m.files.settings;
		s.corner = true;
		s.recap = "full";
		s.mini = true;
		m.open(Panel::market);
		m.open(Panel::settings);
		auto stamp = m.generation;
		retinue::service::ExileSession state;
		auto& game = std::get<retinue::poe2::state::Snapshot>(state.latest.emplace().reading);
		game.scene = "in_game";
		game.player.emplace().gold = 400;
		state.progress.emplace().session.net_gold = 300;
		HudProjection hud;
		auto local = game;
		auto now = Clock::now();
		auto show = [&]
		{
			auto next = hud.project(m, &local, &state, now, 0);
			m.mount_recap(next.report ? next.report->panel : Panel::hidden);
			return next;
		};
		CHECK(show().corner);
		local.panels["inventory"] = true;
		CHECK_FALSE(show().corner);
		m.present({false, false, {true}}, now);
		auto full = show();
		REQUIRE(full.report);
		CHECK(full.report->panel == Panel::recap_full);
		CHECK(full.report->summary[1].second == "+300");
		CHECK(m.top() == Panel::recap_full);
		CHECK(m.generation == stamp);
		CHECK(m.front().panel == Panel::market);
		CHECK(m.settings_visible());
		m.present({.entries = {false}}, now);
		local.panels.clear();
		now += 10s;
		CHECK(show().report);
		CHECK_FALSE(show().mini);
		CHECK_FALSE(m.afk.until);
		m.swap_recap(Panel::recap_full);
		REQUIRE(m.pending_settings);
		CHECK(m.pending_settings->recap == "mini");
		CHECK(m.files.settings.recap == "full");
		CHECK(m.top() == Panel::recap_full);
		m.shortcut(Shortcut::close);
		CHECK(m.top() == Panel::settings);
		CHECK(m.generation == stamp);
		m.afk.configure(m.pending_settings->recap, now);
		CHECK_FALSE(show().report);
		CHECK(show().mini);
		s.recap = "mini";
		m.present({.entries = {true}}, now);
		REQUIRE(show().report);
		CHECK(m.top() == Panel::recap_mini);
		m.present({false, false, {false}}, now);
		CHECK(m.afk.until == now + 2500ms);
		auto closing = show();
		REQUIRE(closing.report);
		CHECK_FALSE(closing.mini);
		CHECK(closing.report->closing == 3);
		CHECK(hud.deadline() == now + 500ms);
		now += 500ms;
		CHECK(show().report->closing == 2);
		m.present({.entries = {false}}, now);
		now += 2s;
		CHECK_FALSE(show().report);
		CHECK(show().mini);
		m.close_recap(Panel::recap_mini);
		CHECK(m.top() == Panel::settings);
		m.present({false, false, {true}}, now);
		REQUIRE(show().report);
		m.present({true, false, {}}, now);
		CHECK_FALSE(show().report);
		CHECK(show().corner);
	}

	TEST_CASE("a passive AFK arrival preserves exclusive input and releases an expired Mini offscreen")
	{
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		retinue::compute::Executor pool(2);
		auto now = Clock::now();
		p.model.update(
			[&](Model& m)
			{
				m.files.settings.recap = "mini";
				m.open(Panel::evaluate);
				m.front().trade_view.picker = Picker::league;
				auto stamp = m.generation;
				m.present({.entries = {true}}, now);
				m.mount_recap(m.afk.at(now));
				CHECK(m.generation == stamp);
				CHECK(m.top() == Panel::evaluate);
				CHECK(m.item_menu());
				m.shortcut(Shortcut::close);
				CHECK_FALSE(m.item_menu());
				m.shortcut(Shortcut::close);
				CHECK(m.top() == Panel::recap_mini);
				m.present({.entries = {false}}, now);
				return true;
			});
		p.advance(pool, now + 2500ms, nullptr, false);
		CHECK(p.model->top() == Panel::hidden);
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::settings);
				m.preferences.listening = 1;
				m.mount_recap(Panel::recap_full);
				CHECK(m.top() == Panel::settings);
				CHECK(m.preferences.listening == 1);
				return true;
			});
	}

	TEST_CASE("the AFK title swaps through saved preferences and closes only its window")
	{
		using namespace retinue;
		PlayerDirectory profile;
		auto workspace = Workspace::open(profile.root);
		workspace.settings.recap = "full";
		Panels p(std::move(workspace));
		auto art = test::take(open_art(TEST_ART "/poe2"));
		auto tree = overlay(p, art, 1280, 720);
		compute::Executor pool(2);
		p.shortcut(Shortcut::market);
		p.model.update(
			[](Model& m)
			{
				m.present({.entries = {true}}, Clock::now());
				return true;
			});
		auto click = [&](ui::Point point)
		{
			auto owner = p.model->afk.at(Clock::now());
			p.action(&Model::mount_recap, owner)();
			Hud hud;
			hud.report = Hud::Report{.panel = owner, .summary = {}, .areas = {}};
			p.banner.set(std::move(hud));
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {1280, 720}, art->fonts, {});
			auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
			auto control = frame->pick(point).control;
			REQUIRE(control);
			REQUIRE(control->target.handler.role == ui::Role::button);
			REQUIRE(tree.activate(control->target.handler.action, control->visible));
		};
		click({1090, 83});
		REQUIRE(p.model->pending_settings);
		CHECK(p.model->afk.requested == Panel::recap_full);
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE(p.model->afk.requested == Panel::recap_mini);
		CHECK(Workspace::open(profile.root).settings.recap == "mini");
		click({1042, 220});
		CHECK(p.model->afk.requested == Panel::hidden);
		CHECK(p.model->top() == Panel::market);
	}

	TEST_CASE("AFK edges govern dismissal, mode changes and the grace period")
	{
		using namespace std::chrono_literals;
		AfkSession session;
		auto now = Clock::now();
		session.observe(true, "mini", now);
		session.dismiss();
		session.observe(true, "mini", now + 1s);
		CHECK(session.at(now + 1s) == Panel::hidden);
		session.observe(false, "mini", now + 2s);
		session.observe(true, "mini", now + 3s);
		session.observe(false, "mini", now + 4s);
		session.observe(true, "mini", now + 5s);
		CHECK(session.at(now + 7s) == Panel::recap_mini);
		CHECK_FALSE(session.until);
		session.observe(false, "mini", now + 8s);
		session.configure("full", now + 9s);
		CHECK_FALSE(session.until);
		CHECK(session.at(now + 15s) == Panel::recap_full);
		session.configure("mini", now + 16s);
		CHECK(session.until == now + 18500ms);
		session.configure("full", now + 19s);
		CHECK(session.at(now + 20s) == Panel::hidden);
		session.observe(true, "full", now + 21s);
		session.configure("off", now + 22s);
		CHECK(session.at(now + 23s) == Panel::hidden);
		CHECK_FALSE(session.away);
	}

	TEST_CASE("compact AFK only rotates to existing trade history with a current session")
	{
		using namespace std::chrono_literals;
		Model m(Workspace{});
		m.files.settings.recap = "mini";
		auto now = Clock::now();
		m.present({.entries = {true}}, now);
		retinue::service::ExileSession state;
		auto& game = std::get<retinue::poe2::state::Snapshot>(state.latest.emplace().reading);
		game.scene = "in_game";
		game.player.emplace();
		state.progress.emplace();
		HudProjection hud;
		auto at = [&](unsigned second)
		{
			return hud.project(m, &game, &state, now + std::chrono::seconds(second), second * 1000).report;
		};
		REQUIRE(at(0));
		CHECK_FALSE(at(15)->trade_page);
		m.present({.entries = {Offer{"A", "Ring", "2 chaos", "Test"}}}, now + 16s);
		REQUIRE_FALSE(m.offers.empty());
		m.respond(OfferAction::done, m.offers.front().id);
		CHECK_FALSE(at(16)->trade_page);
		CHECK(at(31)->trade_page);
		m.clear_history();
		CHECK_FALSE(at(32)->trade_page);
		CHECK_FALSE(at(60));
		CHECK_FALSE(hud.deadline());
	}

	TEST_CASE("Mini rotates only available pages while visible and does not project stale receipts")
	{
		using namespace std::chrono_literals;
		Model m(Workspace{});
		m.files.settings.mini = true;
		retinue::service::ExileSession state;
		auto& game = std::get<retinue::poe2::state::Snapshot>(state.latest.emplace().reading);
		game.scene = "in_game";
		game.player.emplace().level = 28;
		auto local = game;
		auto& p = state.progress.emplace();
		p.session.elapsed_ms = 15500;
		p.session.net_xp = 4400;
		state.latest->observed_ms = 1000;
		HudProjection hud;
		auto now = Clock::now();
		auto at = [&](unsigned second)
		{
			return hud.project(m, &local, &state, now + std::chrono::seconds(second), 1000 + second * 1000).mini;
		};
		auto summary = at(0);
		REQUIRE(summary);
		CHECK(summary->rows[0].second == "0:00:15");
		CHECK(summary->rows[1].second == "-");
		CHECK(hud.deadline() == now + 500ms);
		for (unsigned i = 0; i < 5; ++i)
		{
			p.recent.push_back({{"Zone " + std::to_string(i), false, i}, {9000}});
			m.present({.entries = {Offer{"A", "Ring " + std::to_string(i), "2 chaos", "Test"}}}, now);
			m.respond(OfferAction::done, m.offers.front().id);
		}
		CHECK(at(1)->page == RecapPage::summary);
		auto areas = at(16);
		REQUIRE(areas);
		CHECK(areas->page == RecapPage::areas);
		REQUIRE(areas->rows.size() == 5);
		CHECK(areas->rows[1].first == "Zone 0");
		CHECK(areas->rows[1].second == "0:00:09");
		CHECK(hud.deadline() == now + 31s);
		auto trades = at(31);
		REQUIRE(trades);
		CHECK(trades->page == RecapPage::trades);
		REQUIRE(trades->rows.size() == 5);
		CHECK(trades->rows[1].first == "Sold: Ring 4");
		CHECK(trades->rows.back().first == "Sold: Ring 1");
		m.clear_history();
		CHECK(at(32)->page == RecapPage::summary);
		CHECK(at(47)->page == RecapPage::areas);
		local.player->life = 0;
		CHECK_FALSE(at(48));
		CHECK_FALSE(hud.deadline());
		local.player->life = 100;
		CHECK(at(49)->page == RecapPage::summary);
		++local.player->level;
		CHECK_FALSE(at(50));
		--local.player->level;
		CHECK_FALSE(at(60));
		CHECK_FALSE(hud.deadline());
		CHECK_FALSE(hud.project(m, &local, &state, now, 900).mini);
		CHECK_FALSE(hud.project(m, nullptr, &state, now, 1000).mini);
		CHECK_FALSE(hud.project(m, &local, nullptr, now, 1000).mini);
	}

	TEST_CASE("tip deadlines follow inventory entries, recent searches and known game state")
	{
		using namespace std::chrono_literals;
		Tutorial t;
		auto now = Clock::now();
		retinue::poe2::state::Snapshot s;
		s.scene = "in_game";
		s.player.emplace().level = 15;
		s.area.emplace().town = true;
		t.update(now, &s, {}, true);
		CHECK_FALSE(t.deadline);
		s.panels["inventory"] = false;
		t.update(now, &s, {}, true);
		CHECK(t.deadline == now + 10s);
		t.update(now + 10s, &s, {}, true);
		CHECK(t.active == Tip::price);
		t.update(now + 22s, &s, {}, true);
		CHECK_FALSE(t.active);
		s.panels["inventory"] = true;
		t.update(now + 23s, &s, {}, true);
		CHECK(t.active == Tip::inventory);
		t.update(now + 24s, &s, {}, false);
		t.update(now + 25s, &s, {}, true);
		t.update(now + 90s, &s, {}, true);
		CHECK_FALSE(t.active);
		t.search(now + 90s);
		t.search(now + 91s);
		t.update(now + 91s, &s, {}, true);
		CHECK(t.deadline == now + 93s);
		t.search(now + 92s);
		t.update(now + 93s, &s, {}, true);
		CHECK_FALSE(t.active);
		CHECK(t.deadline == now + 94s);
		t.update(now + 94s, &s, {}, true);
		CHECK(t.active == Tip::market);
		t.update(now + 122s, &s, {}, true);
		CHECK_FALSE(t.active);
		CHECK_FALSE(t.deadline);
	}

	TEST_CASE("tutorial controls belong to the relevant game panel and never block the hint body")
	{
		using namespace retinue;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		for (auto tip : {Tip::inventory, Tip::waystone, Tip::market, Tip::price, Tip::dps})
		{
			for (auto [w, h] : {std::pair{1280, 720}, std::pair{3200, 1080}})
			{
				CAPTURE(tip);
				CAPTURE(w);
				Workspace data;
				data.settings.scale = 1.25;
				data.settings.tips.emplace();
				data.settings.keys[unsigned(Shortcut::evaluate)] = {32, true, true, true};
				Panels p(std::move(data));
				p.model.update(
					[&](Model& m)
					{
						m.tutorial.active = tip;
						return true;
					});
				auto tree = overlay(p, art, w, h);
				compute::Graph graph;
				auto task = ui::arrange(graph, test::take(tree.update()), {w, h}, art->fonts, {});
				auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
				auto close = frame->tab({}, false);
				REQUIRE(close);
				auto box = close->visible;
				auto inset = std::max(0., (w - 2.4 * h) / 2);
				auto fit = overlay_scale(w, h, 1.25);
				auto expected = w - inset;
				if (tip == Tip::inventory || tip == Tip::waystone) expected -= h * 8. / 13;
				if (tip == Tip::market) expected = inset + h * 8. / 13 + 244 * fit;
				CHECK(std::abs(box.x + box.width - expected) < 1);
				CHECK(box.y >= 0);
				CHECK(box.bottom() < h);
				CHECK_FALSE(frame->hit({box.x - 100, box.bottom() + 15}));
				REQUIRE(tree.activate(close->target.handler.action));
				CHECK_FALSE(p.model->tutorial.active);
				CHECK(p.model->seen[unsigned(tip)]);
			}
		}
	}

	TEST_CASE("a dismissal during a pending write stays hidden and persists after that write")
	{
		using namespace retinue;
		PlayerDirectory profile;
		compute::Executor pool(2);
		auto data = Workspace::open(profile.root);
		data.settings.tips.emplace();
		REQUIRE(data.save(Document::settings));
		Panels p(std::move(data));
		poe2::state::Snapshot s;
		s.scene = "in_game";
		s.player.emplace().level = 16;
		s.panels["inventory"] = true;
		auto now = Clock::now();
		p.advance(pool, now, &s, true);
		REQUIRE(p.model->tutorial.active == Tip::inventory);
		p.action(&Model::toggle_setting, Setting::corner)();
		REQUIRE(p.model->save);
		p.action(&Model::dismiss_tip, Tip::inventory)();
		p.advance(pool, now, &s, true);
		CHECK_FALSE(p.model->tutorial.active);
		finish_save(p, pool);
		finish_save(p, pool);
		auto current = Workspace::open(profile.root);
		REQUIRE(current.settings.tips);
		CHECK((*current.settings.tips)[unsigned(Tip::inventory)]);
		CHECK_FALSE((*current.settings.tips)[unsigned(Tip::price)]);
		CHECK(current.settings.corner);
	}

	TEST_CASE("results Save starts from the clicked window and never commits another Market action")
	{
		PlayerDirectory profile;
		auto path = profile.root / "market.json";
		constexpr auto original = R"({"folders":["Gear"],"entries":[{"name":"Old","item":{"base":"Gold Ring"}}]})";
		std::ofstream(path) << original;
		auto files = Workspace::open(profile.root);
		files.settings.tips.reset();
		retinue::compute::Executor pool(2);
		Panels p(std::move(files));
		p.model.update(
			[](Model& m)
			{
				m.open(Panel::evaluate);
				auto& t = m.primary.trade_view;
				t.draft.copied_item = "Item Class: Rings\nRarity: Normal\nSapphire Ring";
				t.item.emplace().base = "Sapphire Ring";
				t.item->category = "accessory.ring";
				t.results.emplace().handle = 7;
				t.expanded = true;
				m.new_search();
				m.market.trade_view.draft.base = "Ruby Ring";
				m.saved_searches();
				return true;
			});
		auto save_results = [&]
		{
			auto click = p.actionIn(Pane::primary, &Model::save_search);
			p.action(&Model::activate, Panel::evaluate)();
			click();
			CHECK(p.model->top() == Panel::library);
			CHECK_FALSE(p.model->save);
			CHECK_FALSE(p.model->pending_library);
			CHECK_FALSE(p.model->editor.committing);
		};
		SUBCASE("an idle library switches owner before proposing the new favorite")
		{
			save_results();
			REQUIRE(p.model->market_page == MarketPage::edit);
			CHECK_FALSE(p.model->editor.entry);
			CHECK(p.model->editor.name == "Sapphire Ring");
			p.field(save_name, p.model->editor.name);
			p.action (&Model::commit_search)();
			REQUIRE(p.model->pending_library);
			auto& entries = p.model->pending_library->entries;
			REQUIRE(entries.size() == 2);
			CHECK(entries.front().name == "Old");
			REQUIRE(entries.back().item);
			CHECK(entries.back().item->base == "Sapphire Ring");
			REQUIRE(entries.back().draft);
			CHECK(entries.back().draft->copied_item == p.model->primary.trade_view.draft.copied_item);
		}
		SUBCASE("a rename and move survive peer Save before and after a failed write")
		{
			p.action(&Model::edit_search, 0)();
			p.field(save_name).set("Renamed");
			p.action (&Model::show_folders)();
			p.action(&Model::choose_folder, 1)();
			p.field(save_name, p.model->editor.name);
			auto check_editor = [&]
			{
				save_results();
				CHECK_FALSE(p.model->status.empty());
				CHECK(p.model->market_page == MarketPage::edit);
				CHECK(p.model->editor.entry == 0);
				CHECK(p.model->text(save_name) == "Renamed");
				CHECK(p.model->editor.destination == "Gear");
				CHECK(p.model->library_source().trade_view.draft.base == "Ruby Ring");
			};
			check_editor();
			std::ofstream(path) << "[]";
			p.action (&Model::commit_search)();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			REQUIRE_FALSE(p.model->status.empty());
			REQUIRE(p.model->files.market.entries.size() == 1);
			CHECK(p.model->files.market.entries.front().name == "Old");
			std::ofstream(path) << original;
			check_editor();
			p.action (&Model::commit_search)();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			auto saved = Workspace::open(profile.root);
			REQUIRE(saved.market.entries.size() == 1);
			auto& row = saved.market.entries.front();
			CHECK(row.name == "Renamed");
			CHECK(row.folder == "Gear");
			REQUIRE(row.draft);
			CHECK(row.draft->base == "Gold Ring");
		}
		SUBCASE("a peer cannot consume the editor's pending replacement confirmation")
		{
			p.action(&Model::edit_search, 0)();
			p.field(save_name, p.model->editor.name);
			p.action (&Model::replace_search)();
			REQUIRE(p.model->replacing_search());
			save_results();
			CHECK(p.model->replacing_search());
			CHECK(p.model->library_source().trade_view.draft.base == "Ruby Ring");
		}
		SUBCASE("a pending import keeps its preview and owner")
		{
			p.action (&Model::share_links)();
			p.model.update(
				[](Model& m)
				{
					m.library_source().trade_view.preview = {{"Gear", "", {}, {}}};
					return true;
				});
			save_results();
			CHECK(p.model->market_page == MarketPage::links);
			CHECK(p.model->library_source().trade_view.preview.size() == 1);
		}
	}

	TEST_CASE("flat Evaluate gem favorites verify identity without sending gem as a rarity filter")
	{
		PlayerDirectory profile;
		std::ofstream(profile.root / "market.json") << R"([
			{"name":"Skill","base_type":"Spark","category":"gem.activegem",
			 "text":"Item Class: Skill Gems\nRarity: Gem\nSpark","match_base":true,
			 "rarity":"gem","status":"any","currency":"divine","indexed":"1day",
			 "conditions":[],"filters":{},"level":{}},
			{"name":"Meta","base_type":"Cast on Shock","category":"gem.activegem",
			 "text":"Item Class: Meta Skill Gem\nRarity: Gem\nCast on Shock","match_base":true,
			 "rarity":"gem","status":"securable","conditions":[],"filters":{},"level":{}}
		])";
		auto files = Workspace::open(profile.root);
		REQUIRE(files.market.entries.size() == 2);
		files.market.entries.front().name = "Renamed";
		trade::Draft current;
		current.copied_item = "Item Class: Meta Skill Gem\nRarity: Gem\nCast on Shock";
		current.rarity = "gem";
		files.market.entries.push_back(
			{"Current", "", "", current, {}, SavedItem{"Cast on Shock", "gem.activegem", {}, {}}});
		REQUIRE(files.save(Document::market));
		Model m(Workspace::open(profile.root));
		REQUIRE(m.files.market.entries.size() == 3);
		CHECK(m.files.market.entries.front().name == "Renamed");
		m.files.settings.league = "Current";
		m.show_market();
		auto& t = m.market.trade_view;
		auto inspect = [&](unsigned index, SearchMode mode, std::string category, std::string rarity)
		{
			m.load_search(index, mode);
			REQUIRE(t.busy(Interest::item));
			CHECK_FALSE(t.busy(Interest::search));
			trade::Reply reply;
			reply.revision = t.interest(Interest::item).revision;
			auto& item = reply.item.emplace();
			item.base = index == 0 ? "Spark" : "Cast on Shock";
			item.category = std::move(category);
			item.rarity = std::move(rarity);
			item.automatic = true;
			t.deliver(Interest::item, std::move(reply), Clock::now());
		};
		SUBCASE("run keeps the other saved filters")
		{
			inspect(0, SearchMode::run, "gem.activegem", "Gem");
			REQUIRE(t.busy(Interest::search));
			auto& d = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(d.rarity.empty());
			CHECK(d.copied_item == "Item Class: Skill Gems\nRarity: Gem\nSpark");
			CHECK(d.league == "Current");
			CHECK(d.status == "any");
			CHECK(d.currency == "divine");
			CHECK(d.indexed == "1day");
		}
		SUBCASE("edit does not submit the automatic search")
		{
			inspect(0, SearchMode::edit, "gem.activegem", "Gem");
			REQUIRE(t.item);
			CHECK(t.draft.rarity.empty());
			CHECK_FALSE(t.busy(Interest::search));
		}
		SUBCASE("live accepts the historical Meta Skill Gem category")
		{
			inspect(1, SearchMode::live, "gem.metagem", "Gem");
			REQUIRE(t.busy(Interest::search));
			CHECK(std::get<trade::Search>(*t.interest(Interest::search).request).draft.rarity.empty());
		}
		SUBCASE("a different item rarity cannot widen a legacy replay")
		{
			inspect(0, SearchMode::run, "gem.activegem", "Rare");
			CHECK_FALSE(t.message.empty());
			CHECK_FALSE(t.busy(Interest::search));
		}
		SUBCASE("a different gem category is still a mismatch")
		{
			inspect(0, SearchMode::run, "gem.supportgem", "Gem");
			CHECK_FALSE(t.message.empty());
			CHECK_FALSE(t.busy(Interest::search));
		}
		SUBCASE("current drafts get neither legacy exception")
		{
			REQUIRE(m.files.market.entries.back().draft);
			CHECK(m.files.market.entries.back().draft->rarity == "gem");
			inspect(2, SearchMode::run, "gem.metagem", "Gem");
			CHECK_FALSE(t.message.empty());
			CHECK_FALSE(t.busy(Interest::search));
		}
	}

	TEST_CASE("F9 persists independent search defaults without an open trade pane")
	{
		PlayerDirectory profile;
		auto path = profile.root / "evaluate.json";
		constexpr auto original = R"({"status":"onlineleague","evaluateConfig":{"searchStatusDefaultValue2":"any"},
			"marketConfig":{"searchIndexedDefaultValue":"1day","other":"keep"}})";
		std::ofstream(path) << original;
		retinue::compute::Executor pool(2);
		Panels p(Workspace::open(profile.root));
		p.shortcut(Shortcut::hud);
		REQUIRE(p.model->top() == Panel::settings);
		CHECK(p.model->settings_page == SettingsPage::main);
		auto& initial = p.model->files.settings;
		CHECK(initial.fresh_search(Panel::evaluate).status == "any");
		CHECK(initial.fresh_search(Panel::market).status == "onlineleague");
		CHECK(initial.fresh_search(Panel::market).indexed.empty());
		auto set = [&](SettingsPage page, SearchOption option, std::string id)
		{
			p.action(&Model::settings_screen, page)();
			p.action(&Model::pick_default, option)();
			p.action(&Model::choose_default, option, id)();
			REQUIRE(p.model->save == Document::settings);
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			REQUIRE(p.model->settings_page == page);
			CHECK_FALSE(p.model->preferences.choosing_default);
			CHECK_FALSE(p.model->preferences.committing);
		};
		SUBCASE("each owner survives reopen and unset price is not exact Exalted")
		{
			set(SettingsPage::evaluate, SearchOption::price, "divine");
			set(SettingsPage::evaluate, SearchOption::listed, "12hours");
			set(SettingsPage::evaluate, SearchOption::status, "available");
			set(SettingsPage::market, SearchOption::price, "exalted_divine");
			set(SettingsPage::market, SearchOption::status, "securable");
			auto settings = Workspace::open(profile.root).settings;
			auto evaluate = settings.fresh_search(Panel::evaluate);
			auto market = settings.fresh_search(Panel::market);
			CHECK(evaluate.currency == "divine");
			CHECK(evaluate.indexed == "12hours");
			CHECK(evaluate.status == "available");
			CHECK(market.currency == "exalted_divine");
			CHECK(market.status == "securable");
			CHECK(market.indexed.empty());
			CHECK(settings.status == "onlineleague");
			set(SettingsPage::evaluate, SearchOption::price, "exalted");
			CHECK(Workspace::open(profile.root).settings.evaluate_defaults.currency == "exalted");
			set(SettingsPage::evaluate, SearchOption::price, "");
			set(SettingsPage::evaluate, SearchOption::listed, "");
			auto cleared = Workspace::open(profile.root).settings;
			CHECK(cleared.evaluate_defaults.currency.empty());
			CHECK(cleared.evaluate_defaults.indexed.empty());
			CHECK(cleared.market_defaults == settings.market_defaults);
			std::ifstream input(path);
			std::string bytes;
			std::getline(input, bytes, '\0');
			CHECK(bytes.contains("keep"));
		}
		SUBCASE("popup-only values and a stale Evaluate action cannot write Market preferences")
		{
			p.action(&Model::settings_screen, SettingsPage::evaluate)();
			p.action(&Model::pick_default, SearchOption::listed)();
			p.action(&Model::choose_default, SearchOption::listed, "1hour")();
			CHECK_FALSE(p.model->save);
			auto stale = p.action(&Model::choose_default, SearchOption::listed, "1month");
			p.action(&Model::settings_screen, SettingsPage::market)();
			stale();
			p.action(&Model::pick_default, SearchOption::listed)();
			CHECK_FALSE(p.model->preferences.choosing_default);
			p.action(&Model::pick_default, SearchOption::status)();
			p.action(&Model::choose_default, SearchOption::status, "onlineleague")();
			CHECK_FALSE(p.model->save);
		}
		SUBCASE("a failed write retains the picker and only a successful retry changes the default")
		{
			p.action(&Model::settings_screen, SettingsPage::market)();
			p.action(&Model::pick_default, SearchOption::price)();
			std::ofstream(path) << "{}";
			p.action(&Model::choose_default, SearchOption::price, "annul")();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			CHECK_FALSE(p.model->status.empty());
			CHECK(p.model->preferences.choosing_default == SearchOption::price);
			CHECK(p.model->files.settings.market_defaults.currency.empty());
			std::ofstream(path) << original;
			p.action(&Model::choose_default, SearchOption::price, "annul")();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			CHECK(Workspace::open(profile.root).settings.market_defaults.currency == "annul");
		}
	}

	TEST_CASE("Evaluate builds from preferences, popup filters are local and changing profile rebuilds the request")
	{
		Model m(Workspace{});
		auto& settings = m.files.settings;
		settings.evaluate_defaults = {"divine", "1day", "available"};
		settings.market_defaults = {"chaos", {}, "online"};
		m.open(Panel::evaluate);
		auto& t = m.primary.trade_view;
		auto inspect = [&](bool exchange)
		{
			t.inspect(exchange ? "Orbs" : "Ring", true, settings);
			trade::Reply reply;
			reply.revision = t.interest(Interest::item).revision;
			reply.league = "Standard";
			reply.choices = {
				{"any", "Any", "status"}, {"exalted", "Exalted Orb", "currency"}, {"1month", "Month", "indexed"}};
			auto& item = reply.item.emplace();
			item.automatic = true;
			item.rarity = exchange ? "Currency" : "Rare";
			item.base = exchange ? "Exalted Orb" : "Gold Ring";
			if (exchange) item.instrument = "exalted";
			else
			{
				item.category = "accessory.ring";
				item.profile = "nonunique";
				item.offer_exact = true;
				item.conditions = {"Corrupted"};
				auto& mod = item.modifiers.emplace_back();
				mod.id = "explicit.life";
				mod.resolution = "resolved";
				mod.exact = true;
			}
			t.deliver(Interest::item, std::move(reply), Clock::now());
			REQUIRE(t.busy(Interest::search));
		};
		SUBCASE("popup refresh resets sort and an explicit profile switch reads current defaults")
		{
			inspect(false);
			auto& first = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(first.currency == "divine");
			CHECK(first.indexed == "1day");
			CHECK(first.status == "available");
			CHECK(first.rarity.empty());
			CHECK(t.profile == ProfileId{Profile::quick});
			t.results.emplace().handle = 42;
			for (auto picker : {Picker::status, Picker::currency, Picker::indexed})
			{
				t.draft.sort = "ilvl";
				t.draft.descending = true;
				m.pick(picker);
				m.choose(0);
				REQUIRE(t.busy(Interest::search));
				auto& fresh = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
				CHECK(fresh.sort == "price");
				CHECK_FALSE(fresh.descending);
				CHECK_FALSE(m.save);
			}
			CHECK(t.draft.currency == "exalted");
			CHECK(t.draft.indexed == "1month");
			CHECK(t.draft.status == "any");
			CHECK(settings.evaluate_defaults.currency == "divine");
			CHECK(settings.evaluate_defaults.status == "available");
			CHECK(settings.evaluate_defaults.indexed == "1day");
			settings.evaluate_defaults = {"annul", "3hours", "securable"};
			m.toggle_rarity();
			m.toggle_condition(0);
			t.draft.sort = "indexed";
			t.draft.descending = true;
			m.use_profile({Profile::exact});
			CHECK(t.draft.copied_item == "Ring");
			CHECK(t.draft.league == "Standard");
			CHECK(t.draft.rarity.empty());
			CHECK(t.draft.conditions == std::vector<std::string>{"Corrupted"});
			CHECK(t.draft.currency == "annul");
			CHECK(t.draft.indexed == "3hours");
			CHECK(t.draft.status == "securable");
			CHECK(t.draft.sort == "price");
			CHECK_FALSE(t.draft.descending);
			REQUIRE(t.filter("explicit.life"));
			t.draft.currency = "chaos";
			m.use_profile({Profile::broad});
			REQUIRE(t.filter("explicit.life"));
			CHECK(t.draft.currency == "annul");
		}
		SUBCASE("copied currency uses the exchange quote and status instead of ordinary filters")
		{
			settings.evaluate_defaults.currency = "chaos";
			inspect(true);
			auto& d = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(d.currency == "divine");
			CHECK(d.status == "online");
			CHECK(d.indexed.empty());
		}
	}

	TEST_CASE("Market defaults only seed fresh ordinary searches and gears follow their own windows")
	{
		Model m(Workspace{});
		m.files.settings.league = "Current";
		m.files.settings.evaluate_defaults = {"annul", "1week", "available"};
		m.files.settings.market_defaults = {"chaos", {}, "online"};
		m.open(Panel::evaluate);
		m.open(Panel::market);
		auto& t = m.market.trade_view;
		auto check_new = [&]
		{
			CHECK(t.draft.status == "online");
			CHECK(t.draft.currency == "chaos");
			CHECK(t.draft.indexed.empty());
			CHECK(t.draft.sort == "price");
			CHECK_FALSE(t.draft.descending);
		};
		check_new();
		t.draft.league = "Chosen";
		t.draft.status = "any";
		t.draft.currency = "divine";
		SUBCASE("market gear retargets existing settings and never replaces the current draft")
		{
			m.shortcut(Shortcut::hud);
			m.settings_screen(SettingsPage::session);
			m.activate(Panel::market);
			m.trade_settings();
			CHECK(m.settings_page == SettingsPage::market);
			m.activate(Panel::evaluate);
			m.trade_settings();
			CHECK(m.settings_page == SettingsPage::evaluate);
			CHECK(t.draft.status == "any");
			CHECK(t.draft.currency == "divine");
			CHECK_FALSE(m.save);
		}
		SUBCASE("new search retains league and exchange does not inherit buyout currency")
		{
			m.saved_searches();
			m.new_search();
			check_new();
			CHECK(t.draft.league == "Chosen");
			m.toggle_exchange();
			CHECK(t.exchange);
			CHECK(t.draft.currency.empty());
			CHECK(t.draft.have == std::vector<std::string>{"exalted"});
			m.toggle_exchange();
			check_new();
		}
		SUBCASE("saved requests keep empty price, explicit status and sort")
		{
			trade::Draft d;
			d.base = "Gold Ring";
			d.sort = "ilvl";
			d.descending = true;
			d.status = "any";
			m.files.market.entries.emplace_back("Saved", "", "", d, std::nullopt);
			m.saved_searches();
			m.load_search(0, SearchMode::run);
			REQUIRE(t.busy(Interest::search));
			auto& sent = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(sent.currency.empty());
			CHECK(sent.indexed.empty());
			CHECK(sent.status == "any");
			CHECK(sent.sort == "ilvl");
			CHECK(sent.descending);
			CHECK(sent.league == "Chosen");
		}
		SUBCASE("imported URLs keep omitted filters and source league selection")
		{
			m.share_links();
			t.imported.emplace().base = "Ruby Ring";
			t.imported->currency = "divine";
			m.transfer_ready(m.market);
			CHECK(t.draft.status.empty());
			CHECK(t.draft.currency == "divine");
			CHECK(t.draft.league == "Chosen");
			CHECK_FALSE(t.busy(Interest::search));
		}
		SUBCASE("copied item replay in Market skips both sets of defaults")
		{
			trade::Draft d;
			d.copied_item = "Item Class: Rings\nRarity: Rare\nStorm Circle\nGold Ring";
			d.status = "any";
			d.rarity = "magic";
			d.sort = "indexed";
			d.descending = true;
			m.files.market.entries.push_back(
				{"Saved", "", "", d, {}, SavedItem{"Gold Ring", "accessory.ring", {}, ProfileId{Profile::quick}}});
			m.saved_searches();
			m.load_search(0, SearchMode::run);
			REQUIRE(t.busy(Interest::item));
			trade::Reply reply;
			reply.revision = t.interest(Interest::item).revision;
			auto& item = reply.item.emplace();
			item.base = "Gold Ring";
			item.category = "accessory.ring";
			item.rarity = "Rare";
			t.deliver(Interest::item, std::move(reply), Clock::now());
			REQUIRE(t.busy(Interest::search));
			auto& sent = std::get<trade::Search>(*t.interest(Interest::search).request).draft;
			CHECK(sent.currency.empty());
			CHECK(sent.indexed.empty());
			CHECK(sent.rarity == "magic");
			CHECK(sent.status == "any");
			CHECK(sent.sort == "indexed");
			CHECK(sent.descending);
			m.trade_settings();
			CHECK(m.settings_page == SettingsPage::market);
			CHECK(m.front().evaluation());
			CHECK_FALSE(m.save);
		}
		SUBCASE("gear does not discard unsaved profile edits")
		{
			m.shortcut(Shortcut::hud);
			m.settings_screen(SettingsPage::profiles);
			m.add_profile();
			m.activate(Panel::market);
			m.trade_settings();
			CHECK(m.top() == Panel::settings);
			CHECK(m.settings_page == SettingsPage::profiles);
			REQUIRE(m.preferences.profiles);
			CHECK(m.preferences.profiles->rules.size() == m.files.settings.profiles.rules.size() + 1);
			CHECK_FALSE(m.save);
		}
	}

	TEST_CASE("reopening Notes refreshes only the notebook and its write precondition")
	{
		using namespace std::chrono_literals;
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto original = Workspace::open(profile.root);
		original.notes.push_back({"Route", "R", {"Original"}});
		REQUIRE(original.save(Document::notes));
		Panels p(std::move(original));
		auto finish_read = [&]
		{
			retinue::session::Poll poll;
			std::optional until = Clock::now() + 5s;
			p.watch(poll, until, Clock::now());
			REQUIRE(poll.wait(until));
			p.advance(pool, Clock::now());
		};
		auto open = [&]
		{
			p.action(&Model::open, Panel::notebook)();
			p.advance(pool, Clock::now());
		};
		auto edit = [&]
		{
			p.action(&Model::edit_note, 1u)();
			REQUIRE(p.model->editing);
			p.field(note_title).set("My draft");
		};
		auto save = [&]
		{
			p.action(&Model::update_note, NoteEdit::save)();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
		};

		open();
		finish_read();
		auto peer = Workspace::open(profile.root);
		REQUIRE(peer.notes.size() == 1);
		peer.notes.front().lines = {"External"};
		REQUIRE(peer.save(Document::notes));
		SUBCASE("a failed save retains the draft until close; reopen permits a fresh edit")
		{
			edit();
			save();
			REQUIRE_FALSE(p.model->status.empty());
			REQUIRE(p.model->editing);
			CHECK(p.model->editing->title == "My draft");
			auto external = Workspace::open(profile.root);
			REQUIRE(external.notes.size() == 1);
			CHECK(external.notes.front().title == "Route");
			p.action (&Model::close_window)();
			p.action(&Model::toggle_setting, Setting::corner)();
			p.advance(pool, Clock::now());
			p.action(&Model::open, Panel::notebook)();
			finish_save(p, pool);
			auto stale = p.action(&Model::read_note, 0u);
			finish_read();
			stale();
			CHECK_FALSE(p.model->editing);
			CHECK(p.model->files.settings.corner);
			REQUIRE(p.model->files.notes.size() == 1);
			CHECK(document(p.model->files.notes.front()) == "External");
			edit();
			save();
			auto after = Workspace::open(profile.root);
			REQUIRE(after.notes.size() == 1);
			CHECK(after.notes.front().title == "My draft");
			CHECK(document(after.notes.front()) == "External");
		}
		SUBCASE("a draft started before read delivery never acquires the peer's write precondition")
		{
			p.action (&Model::close_window)();
			open();
			edit();
			finish_read();
			REQUIRE(p.model->editing);
			CHECK(p.model->text(note_title) == "My draft");
			CHECK(document(*p.model->editing) == "Original");
			save();
			CHECK_FALSE(p.model->status.empty());
			auto after = Workspace::open(profile.root);
			REQUIRE(after.notes.size() == 1);
			CHECK(document(after.notes.front()) == "External");
		}
		SUBCASE("malformed replacement blocks writes until repaired and reopened")
		{
			auto path = profile.root / "notes.json";
			std::ofstream(path) << "{";
			p.action (&Model::close_window)();
			open();
			finish_read();
			constexpr auto index = unsigned(Document::notes);
			CHECK_FALSE(p.model->files.issues[index].empty());
			auto rejected = p.model->files;
			CHECK_FALSE(rejected.save(Document::notes));
			std::ofstream(path) << R"({"notes":[{"title":"Fixed","icon":"","image":false,"lines":["Text"]}]})";
			p.action (&Model::close_window)();
			open();
			finish_read();
			CHECK(p.model->files.issues[index].empty());
			REQUIRE(p.model->files.notes.size() == 1);
			CHECK(p.model->files.notes.front().title == "Fixed");
		}
	}

	TEST_CASE("a failed tip dismissal stays quiet and joins the next settings write")
	{
		PlayerDirectory profile;
		retinue::compute::Executor pool(2);
		auto path = profile.root / "evaluate.json";
		constexpr auto original = R"({"tips":{"price":true}})";
		std::ofstream(path) << original;
		Panels p(Workspace::open(profile.root));
		std::ofstream(path) << R"({"show_xp":true})";
		p.action(&Model::dismiss_tip, Tip::inventory)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		REQUIRE_FALSE(p.model->status.empty());
		CHECK(Workspace::open(profile.root).settings.xp);
		REQUIRE_FALSE(p.model->saving);
		p.advance(pool, Clock::now());
		CHECK_FALSE(p.model->saving);
		CHECK_FALSE(p.model->save);
		REQUIRE(p.model->files.settings.tips);
		CHECK_FALSE((*p.model->files.settings.tips)[unsigned(Tip::inventory)]);
		std::ofstream(path) << original;
		auto toggle = [&](Setting setting)
		{
			p.action(&Model::toggle_setting, setting)();
			p.advance(pool, Clock::now());
			finish_save(p, pool);
			REQUIRE_FALSE(p.model->saving);
		};
		SUBCASE("a character transition resets triggers but keeps the user's dismissal")
		{
			p.clear();
			CHECK(p.model->tutorial.dismissed[unsigned(Tip::inventory)]);
			toggle(Setting::corner);
			auto after = Workspace::open(profile.root);
			CHECK(after.settings.corner);
			REQUIRE(after.settings.tips);
			CHECK((*after.settings.tips)[unsigned(Tip::inventory)]);
			CHECK((*after.settings.tips)[unsigned(Tip::price)]);
			CHECK_FALSE((*after.settings.tips)[unsigned(Tip::dps)]);
		}
		SUBCASE("turning Tips off and on deliberately forgets the dismissal")
		{
			toggle(Setting::tips);
			CHECK_FALSE(Workspace::open(profile.root).settings.tips);
			toggle(Setting::tips);
			auto after = Workspace::open(profile.root);
			REQUIRE(after.settings.tips);
			CHECK_FALSE(std::ranges::contains(*after.settings.tips, true));
		}
	}

	TEST_CASE("Evaluate observes the shared trade countdown even after Market closes")
	{
		using namespace std::chrono_literals;
		Panels p(Workspace{});
		auto now = Clock::now();
		p.model.update(
			[&](Model& m)
			{
				m.primary.panel = Panel::evaluate;
				m.market.panel = Panel::market;
				auto& market = m.market.trade_view;
				market.search(now);
				trade::Reply failure;
				failure.revision = market.interest(Interest::search).revision;
				failure.status = "rate_limited";
				failure.retry_ms = 2500;
				failure.budget_observed_ns =
					std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
				market.deliver(Interest::search, std::move(failure), now);
				m.market.retire();
				auto& evaluate = m.primary.trade_view;
				evaluate.search(now + 100ms);
				CHECK_FALSE(evaluate.fetching());
				evaluate.sort("price", now + 200ms);
				CHECK_FALSE(evaluate.fetching());
				return true;
			});
		CHECK(p.model->budget->display(now).seconds == 3);
		retinue::session::Poll poll;
		std::optional<Time> until;
		p.watch(poll, until, now);
		CHECK(until == now + 500ms);
		p.model.update(
			[](Model& m)
			{
				m.primary.retire();
				return true;
			});
		until.reset();
		p.watch(poll, until, now);
		CHECK_FALSE(until);
	}

	TEST_CASE("a queued trade page follows updated deadlines without delaying the first fetch")
	{
		using namespace std::chrono_literals;
		auto budget = std::make_shared<TradeBudget>();
		Trade t(budget);
		TradePort port;
		auto now = Clock::now();
		t.search(now);
		trade::Reply search;
		search.revision = t.interest(Interest::search).revision;
		search.handle = 25;
		search.search_id = "current";
		search.next = 0;
		search.budget_observed_ns =
			std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
		search.retry_ms = 2300;
		auto report = search;
		t.deliver(Interest::search, std::move(search), now);
		REQUIRE(t.busy(Interest::page));
		CHECK(t.not_before(Interest::page) <= now);
		trade::Reply page;
		page.revision = t.interest(Interest::page).revision;
		page.handle = 25;
		page.search_id = "current";
		page.next = 10;
		page.listings.emplace_back().id = "a";
		t.deliver(Interest::page, std::move(page), now);
		REQUIRE(t.visible_rows(1, false, true));
		retinue::session::Poll poll;
		std::optional<Time> until;
		port.watch(t, poll, until, now);
		CHECK(until == now + 2300ms);
		report.budget_observed_ns += 100'000'000;
		report.retry_ms = 3100;
		budget->observe(report, now + 100ms);
		until.reset();
		port.watch(t, poll, until, now + 100ms);
		CHECK(until == now + 3200ms);
		report.budget_observed_ns += 100'000'000;
		report.retry_ms = 0;
		budget->observe(report, now + 200ms);
		until.reset();
		port.watch(t, poll, until, now + 200ms);
		CHECK(until == now + 200ms);
	}

	TEST_CASE("trade usage belongs to Evaluate, never to the read-only Inspect window")
	{
		using namespace retinue;
		auto art = test::take(open_art(TEST_ART "/poe2"));
		compute::Executor pool(2);
		auto height = [&](Panel panel, bool usage)
		{
			Panels p(Workspace{});
			p.model.update(
				[&](Model& m)
				{
					m.open(panel);
					auto& item = m.front().trade_view.item.emplace();
					item.base = "Gold Ring";
					item.rarity = "Rare";
					item.level = 82;
					return true;
				});
			if (usage) p.quota.set({.usage = .75});
			auto tree = overlay(p, art, 1200, 900);
			compute::Graph graph;
			auto layout = ui::arrange(graph, test::take(tree.update()), {1200, 900}, art->fonts, {});
			auto frame = test::take(test::run(pool, std::move(graph), layout).second.get());
			return frame->ink->bounds().height;
		};
		CHECK(height(Panel::evaluate, true) > height(Panel::evaluate, false));
		CHECK(height(Panel::inspect, true) == height(Panel::inspect, false));
	}
} // namespace

TEST_CASE("game log state follows the reader through failure and silent recovery, only on subscribed pages")
{
	using namespace std::chrono_literals;
	PlayerDirectory files;
	auto dir = files.root / "logs";
	auto path = dir / "Client.txt";
	retinue::compute::Executor pool(2);
	Client client;
	retinue::session::Loaded game{{1, 1}, (files.root / "PathOfExileSteam.exe").string(), 0, 0, 0};
	client.observe({game, {}}, 1);
	Panels p(Workspace{});
	p.shortcut(Shortcut::hud);
	p.action(&Model::settings_screen, SettingsPage::session)();
	p.model.update(
		[](Model& m)
		{
			m.files.settings.area_log = true;
			return true;
		});
	auto now = Clock::now();
	auto read = [&]
	{
		now += 1s;
		p.follow(client, pool, now);
		retinue::session::Poll poll;
		std::optional<Time> until;
		client.watch(poll, until);
		REQUIRE(poll.wait(Clock::now() + 5s));
		p.follow(client, pool, now);
		CHECK(p.model->log_state == client.log_state());
	};
	read();
	CHECK(p.model->log_title() == "Session recap - Log not found");
	p.action(&Model::settings_screen, SettingsPage::offers)();
	CHECK(p.model->log_title() == "Trade offers");
	p.model.update(
		[](Model& m)
		{
			m.files.settings.offers = true;
			m.files.settings.recap = "mini";
			return true;
		});
	REQUIRE(std::filesystem::create_directory(dir));
	std::ofstream(path) << "history\n";
	read();
	CHECK(p.model->log_title() == "Trade offers");
	p.model.update(
		[](Model& m)
		{
			m.present(
				{.entries = {Offer{"Oak", "Ring", "", "", "", ""}, Presence{"Oak", true}, Tile{"A", 1, 123}, true}});
			return true;
		});
	REQUIRE(p.model->afk.away);
	REQUIRE(p.model->offers.front().offer.here);
	REQUIRE(std::filesystem::remove(path));
	REQUIRE(std::filesystem::create_directory(path));
	read();
	CHECK(p.model->log_title() == "Trade offers - Cannot read log");
	CHECK_FALSE(p.model->afk.away);
	CHECK_FALSE(p.model->tile);
	REQUIRE(p.model->offers.size() == 1);
	CHECK_FALSE(p.model->offers.front().offer.here);
	p.action(&Model::settings_screen, SettingsPage::session)();
	CHECK(p.model->log_title() == "Session recap - Cannot read log");
	REQUIRE(std::filesystem::remove(path));
	std::ofstream(path) << "";
	read();
	CHECK(p.model->log_title() == "Session recap");
	CHECK(p.model->log_state == LogState::listening);
	p.model.update(
		[](Model& m)
		{
			m.files.settings = {};
			return true;
		});
	p.follow(client, pool, now);
	CHECK(p.model->log_state == LogState::inactive);
}

TEST_CASE("only meaningful utility shortcuts are grabbed and the active wheel keeps its physical binding")
{
	Model m(Workspace{});
	auto& s = m.files.settings;
	s.offers = s.stash_wheel = true;
	s.presets = {{"Rings", "Gold Ring", 5, true}};
	m.present({.entries = {Offer{"Oak", "Ring", "", "", "Jewels", "", 1, 2}}});
	std::vector<retinue::session::WindowBinding> keys;
	auto has = [&](Shortcut key)
	{
		m.bindings(keys);
		return std::ranges::contains(keys, unsigned(key), &retinue::session::WindowBinding::id);
	};
	CHECK(has(Shortcut::wait));
	CHECK_FALSE(has(Shortcut::visit));
	CHECK_FALSE(has(Shortcut::locate));
	CHECK_FALSE(has(Shortcut::trade_switch));
	CHECK_FALSE(has(Shortcut::next));
	m.stash_open = true;
	CHECK(has(Shortcut::locate));
	m.present({.entries = {Offer{"Elm", "Bow", "", "", "", "outgoing"}}});
	REQUIRE(has(Shortcut::trade_switch));
	m.shortcut(Shortcut::trade_switch);
	CHECK(has(Shortcut::visit));
	CHECK_FALSE(has(Shortcut::gone));
	CHECK_FALSE(has(Shortcut::wait));
	CHECK(has(Shortcut::preset));
	m.begin_wheel(Shortcut::stash, {.5, .5});
	REQUIRE(m.wheel);
	CHECK(has(Shortcut::stash));
	CHECK(has(Shortcut::close));
	CHECK_FALSE(has(Shortcut::visit));
	CHECK_FALSE(has(Shortcut::preset));
	m.cancel_wheel();
	m.open(Panel::settings);
	CHECK_FALSE(has(Shortcut::discard));
	CHECK_FALSE(has(Shortcut::preset));
	CHECK_FALSE(has(Shortcut::stash));
	CHECK(has(Shortcut::evaluate));
	m.open(Panel::notebook);
	m.edit_note(0);
	CHECK_FALSE(has(Shortcut::evaluate));
	m.shortcut(Shortcut::evaluate);
	CHECK(m.editing);
	CHECK(has(Shortcut::hud));
	m.clipboard_failed({});
	REQUIRE(m.feedback);
	CHECK(m.feedback->message == "Could not copy to clipboard");
	CHECK(m.editing);
}

TEST_CASE("keyboard changes and defaults use a private draft until Save succeeds")
{
	PlayerDirectory files;
	auto data = Workspace::open(files.root);
	data.settings.keys[0] = {'j', true};
	REQUIRE(data.save(Document::settings));
	Panels p(std::move(data));
	retinue::compute::Executor pool(2);
	p.shortcut(Shortcut::hud);
	p.action(&Model::settings_screen, SettingsPage::shortcuts)();
	p.action (&Model::restore_keys)();
	REQUIRE(p.model->preferences.keys);
	CHECK((*p.model->preferences.keys)[0].symbol == 'e');
	p.shortcut(Shortcut::close);
	CHECK_FALSE(p.model->save);
	CHECK_FALSE(p.model->preferences.keys);
	CHECK(p.model->files.settings.keys[0].symbol == 'j');
	p.action(&Model::settings_screen, SettingsPage::shortcuts)();
	for (unsigned n : {0u, 1u})
	{
		p.action(&Model::listen, n)();
		p.action(&Model::capture, retinue::session::Chord{unsigned('k' + n), true})();
	}
	CHECK_FALSE(p.model->save);
	CHECK(p.model->files.settings.keys[0].symbol == 'j');
	bool conflict = false;
	SUBCASE("conflict leaves the edited chords available for correction")
	{
		auto other = Workspace::open(files.root);
		other.settings.scale = 1.2;
		REQUIRE(other.save(Document::settings));
		conflict = true;
	}
	SUBCASE("two assignments publish together") {}
	p.action (&Model::save_keys)();
	p.advance(pool, Clock::now());
	finish_save(p, pool);
	auto after = Workspace::open(files.root);
	CHECK(after.settings.keys == p.model->files.settings.keys);
	if (conflict)
	{
		CHECK(after.settings.keys[0].symbol == 'j');
		CHECK(after.settings.scale == 1.2);
		REQUIRE(p.model->preferences.keys);
		CHECK((*p.model->preferences.keys)[1].symbol == 'l');
		CHECK_FALSE(p.model->status.empty());
	}
	else
	{
		CHECK(after.settings.keys[0].symbol == 'k');
		CHECK(after.settings.keys[1].symbol == 'l');
		CHECK(p.model->settings_page == SettingsPage::main);
	}
}

TEST_CASE("a notebook write completes in its own window across F9, not in a replacement editor")
{
	PlayerDirectory files;
	auto w = Workspace::open(files.root);
	w.notes = {{"One", "1", {"a"}}, {"Two", "2", {"b"}}};
	REQUIRE(w.save(Document::notes));
	Panels p(std::move(w));
	retinue::compute::Executor pool(2);
	p.shortcut(Shortcut::notes);
	p.action(&Model::read_note, 1u)();
	auto remove = [&]
	{
		p.action(&Model::update_note, NoteEdit::remove)();
		p.action(&Model::update_note, NoteEdit::remove)();
		p.advance(pool, Clock::now());
		REQUIRE(p.model->saving);
	};
	SUBCASE("delete last row then open Settings before acknowledgement")
	{
		remove();
		p.shortcut(Shortcut::hud);
		finish_save(p, pool);
		CHECK(p.model->top() == Panel::settings);
		p.shortcut(Shortcut::hud);
		CHECK(p.model->active == 0);
		CHECK_FALSE(p.model->editing);
		REQUIRE(p.model->files.notes.size() == 1);
		CHECK(p.model->files.notes.front().title == "One");
		p.action(&Model::update_note, NoteEdit::remove)();
		CHECK_FALSE(p.model->pending_notes);
	}
	SUBCASE("reorder and open a different list editor before acknowledgement")
	{
		p.action(&Model::move_entry, EntryList::notes, true)();
		p.advance(pool, Clock::now());
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::replies)();
		finish_save(p, pool);
		CHECK(p.model->settings_page == SettingsPage::replies);
		REQUIRE(p.model->editing);
		CHECK(p.model->active == 1);
		CHECK(p.model->editing->title == "Two");
		p.shortcut(Shortcut::hud);
		remove();
		finish_save(p, pool);
		REQUIRE(p.model->files.notes.size() == 1);
		CHECK(p.model->files.notes.front().title == "One");
	}
	SUBCASE("closed editor does not claim its successor")
	{
		remove();
		p.action(&Model::open, Panel::commands)();
		finish_save(p, pool);
		CHECK(p.model->top() == Panel::commands);
		CHECK_FALSE(p.model->editing);
		CHECK(p.model->files.notes.size() == 1);
	}
}

TEST_CASE("a preset has its own category and draft through Settings, tab switches and reorder")
{
	PlayerDirectory files;
	auto w = Workspace::open(files.root);
	w.settings.presets = {{"Ring", "Gold", 5, true}, {"Jewel", "Ruby", 6, true}, {"Town", "/town", 7, false}};
	REQUIRE(w.save(Document::settings));
	Panels p(std::move(w));
	retinue::compute::Executor pool(2);
	p.action(&Model::open, Panel::stash)();
	p.action(&Model::edit_preset, 1u)();
	p.field(command_name).set("Gem");
	p.field(command).set("Sapphire");
	SUBCASE("F9 and reopening an existing utility are distinct from cancelling Add search")
	{
		p.shortcut(Shortcut::close);
		p.shortcut(Shortcut::hud);
		p.action(&Model::open, Panel::stash)();
		p.action(&Model::edit_preset, 3u)();
		p.field(command_name).set("Test");
		p.field(command).set("Essence");
		p.shortcut(Shortcut::hud);
		CHECK_FALSE(p.model->settings_visible());
		CHECK(p.model->top() == Panel::stash);
		REQUIRE(p.model->preset);
		CHECK(p.model->text(command_name) == "Test");
		p.shortcut(Shortcut::hud);
		CHECK(p.model->top() == Panel::settings);
		p.action(&Model::open, Panel::stash)();
		REQUIRE(p.model->preset);
		CHECK(p.model->text(command) == "Essence");
		CHECK(p.model->top() == Panel::stash);
		p.shortcut(Shortcut::close);
		CHECK_FALSE(p.model->preset);
		CHECK(p.model->top() == Panel::stash);
		p.shortcut(Shortcut::close);
		CHECK(p.model->top() == Panel::settings);
		CHECK_FALSE(p.model->save);
		CHECK(Workspace::open(files.root).settings.presets == p.model->files.settings.presets);
	}
	SUBCASE("changing categories drops the old editor, never converts a stash entry to a command")
	{
		p.action(&Model::open, Panel::commands)();
		CHECK_FALSE(p.model->preset);
		p.action(&Model::edit_preset, 1u)();
		CHECK_FALSE(p.model->preset);
		p.action(&Model::save_preset, false)();
		CHECK_FALSE(p.model->save);
		CHECK(Workspace::open(files.root).settings.presets == p.model->files.settings.presets);
	}
	SUBCASE("F9 does not invalidate an outstanding move or discard its editor")
	{
		p.action(&Model::move_entry, EntryList::presets, true)();
		p.advance(pool, Clock::now());
		p.shortcut(Shortcut::hud);
		p.action(&Model::settings_screen, SettingsPage::shortcuts)();
		finish_save(p, pool);
		CHECK(p.model->settings_page == SettingsPage::shortcuts);
		p.shortcut(Shortcut::hud);
		REQUIRE(p.model->preset);
		CHECK(p.model->preset->index == 0);
		CHECK(p.model->text(command_name) == "Gem");
		p.action(&Model::save_preset, false)();
		p.advance(pool, Clock::now());
		finish_save(p, pool);
		auto after = Workspace::open(files.root).settings.presets;
		REQUIRE(after.size() == 3);
		CHECK(after.front().stash);
		CHECK(after.front().value == "Sapphire");
		CHECK(after[1].value == "Gold");
		CHECK(after.back().value == "/town");
	}
}

TEST_CASE("Enter advances utility fields before a preset save or a multiline note edit")
{
	using namespace retinue;
	using session::Key;
	using session::Pointer;
	Panels p(Workspace{});
	enum class Path
	{
		immediate,
		toggle_settings,
		markdown
	};
	auto path = Path::immediate;
	SUBCASE("Enter accepts the search immediately") {}
	SUBCASE("F9 preserves text typed into the mounted Add search editor")
	{
		path = Path::toggle_settings;
	}
	SUBCASE("Markdown")
	{
		path = Path::markdown;
	}
	if (path == Path::markdown)
	{
		p.action(&Model::open, Panel::notebook)();
		p.action(&Model::edit_note, 0u)();
	}
	else
	{
		p.action(&Model::open, Panel::stash)();
		p.action(&Model::edit_preset, 0u)();
	}
	auto art = test::take(open_art(TEST_ART "/poe2"));
	auto tree = overlay(p, art, 1280, 900);
	compute::Executor pool(2);
	ui::Surface surface{{1280, 900}};
	session::Controls controls(p);
	controls.attach(&tree);
	auto& input = surface.input();
	auto paint = [&]
	{
		compute::Graph graph;
		auto task = test::take(surface.draw(graph, test::take(paint::Buffer::allocate({1280, 900})),
			test::take(tree.update()), {1280, 900}, art->fonts, {}));
		auto frame = test::take(test::run(pool, std::move(graph), task).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		controls.presented(input);
	};
	paint();
	auto first = input.accepted()->tab({}, false);
	REQUIRE(first);
	auto field = first;
	while (!field->field)
	{
		field = input.accepted()->tab(field->target, false);
		REQUIRE(field);
		REQUIRE(field->target != first->target);
	}
	auto box = field->visible;
	ui::Point point{box.x + 5, box.y + 5};
	REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, point}, {}));
	REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, point}, {}));
	auto submit = [&](std::string value)
	{
		REQUIRE(controls.editor());
		REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, value, true}, {}));
		REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
	};
	submit("Rare");
	CHECK_FALSE(p.model->save);
	paint();
	if (path == Path::markdown)
	{
		submit("R");
		paint();
		submit("Gold Ring");
		CHECK_FALSE(p.model->save);
		REQUIRE(controls.deliver(input, Key{.code = Key::Code::enter, .pressed = true, .control = true}, {}));
		REQUIRE(p.model->pending_notes);
		auto& row = p.model->pending_notes->entries.front();
		CHECK(row.title == "Rare");
		CHECK(row.icon == "R");
		CHECK(document(row) == "Gold Ring\n");
	}
	else
	{
		if (path == Path::immediate)
		{
			submit("Gold Ring");
		}
		else
		{
			REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, "Gold Ring", true}, {}));
			paint();
			p.shortcut(Shortcut::hud);
			paint();
			REQUIRE(p.model->settings_visible());
			p.shortcut(Shortcut::hud);
			paint();
			REQUIRE(p.model->top() == Panel::stash);
			REQUIRE(p.model->preset);
			CHECK_FALSE(p.model->save);
			p.action(&Model::save_preset, false)();
		}
		REQUIRE(p.model->pending_settings);
		auto& row = p.model->pending_settings->presets.front();
		CHECK(row.name == "Rare");
		CHECK(row.value == "Gold Ring");
	}
}
