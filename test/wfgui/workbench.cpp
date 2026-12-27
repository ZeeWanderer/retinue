#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>
import retinue.test;
import retinue.wfgui.app;
import retinue.protocol.mutation;
import retinue.protocol.warframe.alerts;

namespace
{
	using namespace retinue;
	using namespace retinue::wfgui;
	using test::take;

	constexpr std::uint64_t future_expiry_ms = 4'102'444'800'000; // 2100-01-01 UTC

	TEST_CASE("Desktop resize hits follow the fitted UI scale and extend corners only along the border")
	{
		Resources art;
		Preferences prefs({}, 100);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent size{1200, 820};
		w.resize(size, 2, false);
		auto hit = [&](double x, double y)
		{
			return w.resize_border().hit(size, {x, y});
		};
		using enum wayland::Edge;
		CHECK(hit(0, 10) == left);
		CHECK(hit(1195, 400) == right);
		CHECK(hit(600, 4.99) == top);
		CHECK(hit(600, 815) == bottom);
		CHECK(hit(9, 1) == top_left);
		CHECK(hit(1199, 9) == top_right);
		CHECK(hit(1, 810) == bottom_left);
		CHECK(hit(1190, 819) == bottom_right);
		CHECK_FALSE(hit(5, 5));
		CHECK_FALSE(hit(1194, 814));
		CHECK_FALSE(hit(-1, 1));
		CHECK_FALSE(hit(1, -1));
		CHECK_FALSE(hit(1200, 1));
		CHECK_FALSE(hit(1, 820));

		w.scale_to(150);
		CHECK(hit(14, 7) == top_left);
		CHECK(hit(15, 7) == top);
		CHECK_FALSE(hit(8, 8));
		w.navigate([](Navigation& n) { n.present(Layer::modal); });
		CHECK_FALSE(hit(1, 1));
		w.navigate([](Navigation& n) { n.escape(); });
		CHECK(hit(1, 1) == top_left);
	}

	std::shared_ptr<service::Arsenal> stock()
	{
		auto page = std::make_shared<service::Arsenal>();
		page->observed = true;
		for (unsigned i = 0; i < 36; ++i)
		{
			auto& row = page->items.emplace_back();
			row.id = row.name = "Tool " + std::to_string(i);
			row.category = "Melee";
			row.components = {{"h", "Handle", "", "handle", 1, 1}, {"h", "Handle", "", "handle", 1, 1}};
		}
		return page;
	}

	TEST_CASE("A wildcard book filter is not an exact market listing")
	{
		service::ListingInfo book;
		book.item_id = "test";
		service::MarketVariant variant;
		CHECK(can_list(book, variant));
		book.limits.rank = 5;
		CHECK_FALSE(can_list(book, variant));
		variant.rank = 0;
		CHECK(can_list(book, variant));
		variant.rank = 6;
		CHECK_FALSE(can_list(book, variant));
		variant.rank = 5;
		book.subtypes = {"intact", "radiant"};
		CHECK_FALSE(can_list(book, variant));
		variant.subtype = "radiant";
		CHECK(can_list(book, variant));
		variant.charges = 0;
		CHECK_FALSE(can_list(book, variant));
	}

	TEST_CASE("Market whispers describe the selected listing, not the currently requested filters")
	{
		service::PublicBook::Offer offer{"Trader", "ingame", 24, 9, 3, {0, 2, {}, {}, {}}};
		CHECK(trade_whisper(offer, "Mod", service::OrderSide::sell) ==
			  "/w Trader Hi! I want to buy: x3 \"Mod (Rank 0, Charges 2)\" for 24 platinum. (warframe.market)");
		offer.per_trade = 1;
		offer.variant = {{}, {}, {}, {}, "radiant"};
		CHECK(trade_whisper(offer, "Relic", service::OrderSide::buy) ==
			  "/w Trader Hi! I want to sell: \"Relic (radiant)\" for 24 platinum. (warframe.market)");
		offer.user = "Bad\nName";
		CHECK(trade_whisper(offer, "Mod", service::OrderSide::buy).empty());
		offer.user.clear();
		CHECK(trade_whisper(offer, "Mod", service::OrderSide::buy).empty());
	}

	TEST_CASE("Market lookup overlays the retained book and clipboard offers belong to a single accepted action")
	{
		auto art = take(Resources::open());
		Preferences prefs({}, 125);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent dims{1200, 820};
		w.resize(dims, 1, false);
		w.select(Page::market);
		w.prices({"mod", "Alias", "mod"});
		REQUIRE(w.navigation->drawer());
		auto book = std::make_shared<service::PublicBook>();
		book->item.name = "Test Mod";
		book->item.item_id = "mod";
		book->item.bulk_tradable = true;
		for (unsigned i = 0; i < 25; ++i) book->sell.push_back({"Trader", "ingame", 24 + i, 9, 3, {0, {}, {}, {}, {}}});
		book->buy.push_back({"Buyer", "online", 17, 3, 3, {}});
		DesktopState data;
		auto set_book = [&]
		{
			data.book_item = std::make_shared<service::ListingInfo const>(book->item);
			data.book.value = std::make_shared<service::Sale const>(service::Sale{"mod", 24, 60000, book});
		};
		set_book();
		auto account = std::make_shared<service::MarketAccount>();
		account->account = "account";
		data.account.value = account;
		struct Transfer final : session::Clipboard
		{
			std::string message;
			unsigned serial{}, count{};
			bool offer(std::string_view text, unsigned s) override
			{
				message = text;
				serial = s;
				++count;
				return true;
			}
			bool read(std::uint64_t) override
			{
				return false;
			}
		} clipboard;
		auto tree = w.compose();
		compute::Executor pool(3);
		ui::Surface surface(dims);
		auto buffer = take(paint::Buffer::allocate(dims));
		session::Controls controls(w, &clipboard);
		controls.attach(&tree);
		auto& input = surface.input();
		auto time = ui::Time::clock::now();
		auto render = [&]
		{
			w.publish(data);
			time += std::chrono::milliseconds(300);
			compute::Graph graph;
			auto target = take(surface.draw(
				graph, std::move(buffer), take(tree.update()), {dims.width, dims.height}, art.fonts, {.time = time}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			controls.presented(input);
			buffer = std::move(frame).release();
		};
		using Code = session::Key::Code;
		auto key = [&](Code code, std::string text = {})
		{
			REQUIRE(controls.deliver(
				input, session::Key{.code = code, .text = std::move(text), .pressed = true, .serial = 71}, time));
		};
		using Phase = session::Pointer::Phase;
		auto point = [&](Phase phase, ui::Point pos)
		{
			REQUIRE(controls.deliver(input,
				session::Pointer{phase, pos, ui::PointerButton::primary, phase == Phase::release ? 53u : 51u}, time));
		};
		render();
		render();
		REQUIRE(w.demand().market->query.empty());
		auto area = surface.accepted()->scroll_at({960, 480});
		REQUIRE(area);
		REQUIRE(area->maximum > 0);
		auto first = ui::Point{960, area->viewport.y + 20};
		point(Phase::press, first);
		point(Phase::release, first);
		REQUIRE(clipboard.count == 1);
		CHECK(clipboard.serial == 53);
		CHECK(clipboard.message == trade_whisper(book->sell[0], book->item.name, service::OrderSide::sell));
		key(Code::enter);
		CHECK(clipboard.count == 2);
		CHECK(clipboard.serial == 71);
		w.whisper("not an activation");
		CHECK(clipboard.count == 2);
		point(Phase::press, first);
		book = std::make_shared<service::PublicBook>(*book);
		book->sell.front().user = "Different";
		set_book();
		render();
		point(Phase::release, first);
		CHECK(clipboard.count == 2);
		w.lookup.find();
		render();
		render();
		REQUIRE(controls.editor() == w.lookup.editor);
		key(Code::other, "  se ");
		CHECK(w.demand().market->query == "se");
		CHECK(w.demand().market->book->slug == "mod");
		data.matches.value = std::make_shared<MarketLookup::Rows>(
			MarketLookup::Rows{{"one", "Duplicate", {}}, {"two", "Duplicate", {}}});
		render();
		key(Code::down);
		CHECK(w.lookup.selected() == 0);
		CHECK_FALSE(controls.moving());
		key(Code::escape);
		CHECK(w.navigation->drawer());
		CHECK(w.lookup.term().empty());
		CHECK(w.demand().market->book->slug == "mod");
		key(Code::enter);
		CHECK(w.demand().market->submitted == 1);
		render();
		key(Code::up);
		CHECK(w.lookup.selected() == 1);
		key(Code::enter);
		REQUIRE(w.navigation->listing());
		CHECK(w.navigation->listing()->slug == "two");
		CHECK(w.lookup.text() == "Duplicate");
		CHECK(w.demand().market->query.empty());
		CHECK(w.demand().market->book->slug == "two");
		w.open_market("not_valid?url");
		CHECK(w.website.empty());
		w.open_market("two");
		CHECK(w.website == "https://warframe.market/items/two");
		w.prices({"mod", "Alias", "mod"});
		render();
		CHECK(w.post.price().empty());
		w.set_lot(3);
		CHECK(w.post.price() == "24");
		data.book = {{}, {}, true};
		render();
		CHECK(w.post.price().empty());
		CHECK(w.post.quantity() == "3");
		set_book();
		render();
		CHECK(w.post.price() == "24");
		w.set_book_side(service::OrderSide::buy);
		CHECK(w.post.price() == "17");
		render();
		auto step = [&](std::string_view field, bool up)
		{
			auto regions = surface.accepted()->inspect();
			auto it = std::ranges::find(regions, field, &ui::RegionBounds::name);
			REQUIRE(it != regions.end());
			auto box = it->visible;
			ui::Point p{box.right() - box.width * .11, box.y + box.height * (up ? .25 : .75)};
			point(Phase::press, p);
			point(Phase::release, p);
			render();
		};
		step("market.price", true);
		CHECK(w.post.price() == "18");
		step("market.quantity", true);
		CHECK(w.post.quantity() == "6");
		step("market.quantity", false);
		CHECK(w.post.quantity() == "3");
		w.set_book_side(service::OrderSide::sell);
		data.book = {{}, {}, true};
		render();
		CHECK(w.post.price() == "18");
		w.post.price_input().set("29");
		set_book();
		render();
		CHECK(w.post.price() == "29");
		w.start_order(service::OrderSide::sell);
		REQUIRE(w.navigation->layer() == Layer::modal);
		CHECK(w.draft->title == "Test Mod");
		CHECK(w.draft->order.per_trade == 3);
		CHECK(w.draft->quantity == "3");
		CHECK(w.draft->price == "29");
		render();
		key(Code::escape);
		CHECK(w.navigation->layer() == Layer::none);
		CHECK(w.navigation->drawer());
		CHECK_FALSE(w.desktop.data().account_pending);
	}

	TEST_CASE("Order filters distinguish hidden, unknown, and insufficient stock and keep selection by terms")
	{
		OrderDesk desk;
		DesktopState state;
		auto account = std::make_shared<service::MarketAccount>();
		account->account = "account";
		account->cursor = {9, 8};
		account->orders = {{"one", "mod", service::OrderSide::sell, 4, 9, true, 0, {}, {}, {}, 3, {}},
			{"two", "mod", service::OrderSide::sell, 44, 1, false, 1, {}, {}, {}, {}, {}},
			{"three", "unknown", service::OrderSide::buy, 10, 6, false, {}, {}, {}, {}, {}, {}}};
		auto items = std::make_shared<OrderItems>();
		auto& item = (*items)["mod"];
		item.slug = "test";
		item.item.name = "Test Mod";
		item.category = service::OrderCategory::mods;
		item.by_rank = {8, 0};
		state.account.value = account;
		state.order_items.value = items;
		desk.publish(state);
		REQUIRE(desk.cards()->size() == 3);
		desk.toggle("one");
		desk.choose(OrderField::visibility, 2);
		CHECK(desk.cards()->size() == 2);
		desk.choose(OrderField::stock, 3);
		REQUIRE(desk.cards()->size() == 1);
		CHECK(desk.cards()->front().row.id == "three");
		auto selected = desk.review(OrderAction::remove_selected, {});
		REQUIRE(selected);
		CHECK(std::get<service::RemoveOrder>(selected->changes.front()).id == "one");
		auto filtered = desk.review(OrderAction::remove_filtered, {});
		REQUIRE(filtered);
		CHECK(std::get<service::RemoveOrder>(filtered->changes.front()).id == "three");
		desk.choose(OrderField::visibility, 0);
		desk.choose(OrderField::stock, 2);
		desk.choose(OrderField::category, 1 + unsigned(service::OrderCategory::mods));
		desk.query().set("tEST");
		desk.choose(OrderField::sort, 2);
		REQUIRE(desk.cards()->size() == 2);
		CHECK(desk.cards()->front().row.id == "two");
		CHECK(desk.cards()->front().owned == 0);
		CHECK_FALSE(desk.review(OrderAction::reconcile, {}));
		auto reconcile = desk.review(OrderAction::reconcile, stock());
		REQUIRE(reconcile);
		REQUIRE(reconcile->changes.size() == 2);
		CHECK(std::get<service::MarketOrder>(reconcile->changes[0]).quantity == 6);
		CHECK(std::get<service::RemoveOrder>(reconcile->changes[1]).id == "two");
		auto changed = std::make_shared<service::MarketAccount>(*account);
		++changed->cursor.revision;
		++changed->orders.front().platinum;
		changed->orders.front().charges = 2;
		state.account.value = changed;
		desk.publish(state);
		CHECK(desk.selected().empty());
		CHECK_FALSE(desk.review(OrderAction::reconcile, stock()));
		CHECK_FALSE(desk.review(OrderAction::remove_selected, {}));
	}

	TEST_CASE("Order draft limits apply to zero ranks, charges, stars, subtype and whole lots")
	{
		OrderDraft d;
		d.order = {"one", "mod", service::OrderSide::sell, 15, 6, true, 0, 2, 1, 1, 3, "regular"};
		d.item = service::ListingInfo{"mod", "Test Mod", {}, {10, 5, 2, 2, {}}, {"regular", "other"}, true};
		d.prepare();
		REQUIRE(d.checked());
		CHECK(d.checked()->rank == 0);
		d.rank = "11";
		CHECK_FALSE(d.checked());
		d.rank = "10";
		d.charges = "5";
		d.amber = "3";
		CHECK_FALSE(d.checked());
		d.amber = "2";
		d.cyan = "-1";
		CHECK_FALSE(d.checked());
		d.cyan = "0";
		d.subtype = "unknown";
		CHECK_FALSE(d.checked());
		d.subtype = "other";
		d.lot = "4";
		CHECK(d.quantity_steps().next(d.quantity, true) == 8);
		REQUIRE(d.checked());
		CHECK(d.checked()->quantity == 4);
		d.quantity = "8";
		auto row = d.checked();
		REQUIRE(row);
		CHECK(row->quantity == 8);
		CHECK(row->rank == 10);
		CHECK(row->charges == 5);
		CHECK(row->amber_stars == 2);
		CHECK(row->cyan_stars == 0);
		CHECK(row->subtype == "other");
		CHECK(row->per_trade == 4);
		d.intent = Intent::close;
		d.prepare();
		CHECK(d.quantity == "3");
		CHECK(d.quantity_steps().next(d.quantity, true) == 6);
		CHECK_FALSE(d.quantity_steps().next("6", true));
		d.intent = Intent::save;
		d.item.reset();
		d.quantity = "6";
		CHECK(d.checked() == d.order);
		d.item.emplace();
		d.item->item_id = d.order.item;
		d.item->limits.rank = 10;
		d.item->bulk_tradable = true;
		d.order.rank.reset();
		d.order.per_trade.reset();
		d.prepare();
		CHECK(d.rank.empty());
		CHECK(d.checked() == d.order);
		d.rank = "0";
		REQUIRE(d.checked());
		CHECK(d.checked()->rank == 0);
	}

	TEST_CASE("Existing order terms bound variant edits without a complete catalog")
	{
		OrderDraft d;
		d.order = {"one", "mod", service::OrderSide::sell, 15, 7, false, 5, 3, 2, 1, 3, "intact"};
		d.prepare();
		CHECK(d.limits().rank == 5);
		CHECK(d.lot_editable());
		d.rank = "0";
		d.charges = "2";
		d.amber = "1";
		d.cyan = "0";
		d.lot = "4";
		CHECK(d.quantity_steps().next(d.quantity, true) == 8);
		service::MarketOrder expected{"one", "mod", service::OrderSide::sell, 15, 4, false, 0, 2, 1, 0, 4, "intact"};
		CHECK(d.checked() == expected);
		d.lot = "7";
		CHECK_FALSE(d.checked());
		d.lot = "1";
		REQUIRE(d.checked());
		CHECK(d.checked()->quantity == 7);
		CHECK(d.checked()->per_trade == 1);
		d.charges = "4";
		CHECK_FALSE(d.checked());
		d.charges = "3";
		d.subtype = "radiant";
		CHECK_FALSE(d.checked());

		d.item.emplace();
		d.item->item_id = "mod";
		d.item->limits.rank = 2;
		d.prepare();
		REQUIRE(d.checked());
		CHECK(d.checked()->rank == 5);
		d.rank = "6";
		CHECK_FALSE(d.checked());
		d.item.reset();
		d.order.rank = 0;
		d.order.amber_stars.reset();
		d.order.per_trade.reset();
		d.prepare();
		CHECK(d.limits().rank == 0);
		CHECK_FALSE(d.limits().amber_stars);
		CHECK_FALSE(d.lot_editable());
		d.rank = "1";
		CHECK_FALSE(d.checked());
		d.rank = "0";
		d.amber = "0";
		CHECK_FALSE(d.checked());
		d.amber.clear();
		d.lot = "2";
		CHECK_FALSE(d.checked());
	}

	TEST_CASE("Visibility alone preserves a partial lot, edits normalize and completion stays exact")
	{
		OrderDraft d;
		d.order = {"one", "mod", service::OrderSide::sell, 15, 7, false, 0, 3, {}, {}, 3, "intact"};
		d.item = service::ListingInfo{"mod", "Test Mod", {}, {10, 5, {}, {}, {}}, {}, true};
		d.prepare();
		d.visible = true;
		auto shown = d.order;
		shown.visible = true;
		CHECK(d.checked() == shown);
		d.rank = "5";
		shown.rank = 5;
		shown.quantity = 6;
		CHECK(d.checked() == shown);
		d.quantity = "1";
		REQUIRE(d.checked());
		CHECK(d.checked()->quantity == 3);
		d.quantity = "0";
		CHECK_FALSE(d.checked());
		d.intent = Intent::close;
		d.prepare();
		CHECK_FALSE(d.lot_editable());
		CHECK_FALSE(d.limits().rank);
		d.quantity = "7";
		CHECK_FALSE(d.checked());
	}

	TEST_CASE("New orders normalize positive quantities only within catalog terms")
	{
		OrderDraft d;
		d.order = {{}, "mod", service::OrderSide::buy, 15, 7, true, 5, {}, {}, {}, 3, {}};
		d.prepare();
		CHECK_FALSE(d.limits().rank);
		CHECK_FALSE(d.lot_editable());
		CHECK_FALSE(d.checked());
		d.item = service::ListingInfo{"mod", "Test Mod", {}, {4, {}, {}, {}, {}}, {}, true};
		CHECK_FALSE(d.checked());
		d.rank = "4";
		REQUIRE(d.checked());
		CHECK(d.checked()->quantity == 6);
		d.item->bulk_tradable = false;
		CHECK_FALSE(d.checked());
		d.lot = "1";
		d.item->item_id = "other";
		CHECK_FALSE(d.checked());
	}

	TEST_CASE("Part actions use the individual recipe slot, not the full stack or the current row number")
	{
		auto items = stock();
		auto& row = items->items.front();
		row.components = {{"/blade", "Blade", "", "", 2, 3, 1, 2, {"/blade_bp"}, .25, true, true},
			{"/blade", "Blade", "", "", 2, 3, 1, 1, {"/blade_bp"}, .25, true, true}};
		Card card;
		card.equipment = {items, &row};
		card.observed = true;
		auto first = ItemActions::part(card, 0), second = ItemActions::part(card, 1);
		CHECK(first.side() == service::OrderSide::buy);
		CHECK(second.side() == service::OrderSide::sell);
		CHECK(first.hint() == "Blade | 3 / 2 | Blueprint owned | In owned relics");
		CHECK(second.hint() == "Blade | 1 / 2 | Blueprint owned | In owned relics");
		REQUIRE(second.ingredient);
		CHECK(second.ingredient->occurrence == 1);
		CHECK(second.item.resolve_component);
		card.observed = false;
		auto unknown = ItemActions::part(card, 0);
		CHECK(unknown.hint() == "Blade | 2 required");
		CHECK(unknown.side() == service::OrderSide::sell);
		CHECK(std::ranges::contains(unknown.choices(), ItemAction::relics));
		row.components[0] = {"ore", "Ore", "", "", 1};
		auto ore = ItemActions::part(card, 0);
		CHECK_FALSE(ore.marketable());
		CHECK((ore.choices() == std::vector<ItemAction>{ItemAction::favorite, ItemAction::foundry}));
	}

	TEST_CASE("The activity rail groups identical errors without hiding distinct failures")
	{
		CHECK(activity_issues({}, {}, {}).empty());
		auto issues = activity_issues("offline", "offline", "offline");
		REQUIRE(issues.size() == 1);
		CHECK(issues.front().count == 3);
		CHECK(issues.front().sources == "Calendar, Alerts, Fissures");
		issues = activity_issues("busy", "unauthorized", "busy");
		REQUIRE(issues.size() == 2);
		CHECK(issues[0].sources == "Calendar, Fissures");
		CHECK(issues[1].reason == "unauthorized");
	}

	TEST_CASE("The rail and notification delivery match the same stored rules")
	{
		service::Fissure item{"x", "Lith", "Capture", "Hepit (Void)", {}, 123, true};
		CHECK(service::matches(item, {"void", "capture", "steelPath", "lith"}));
		CHECK(service::matches(item, {"all", "all", "all", "all"}));
		CHECK_FALSE(service::matches(item, {"earth", "all", "all", "all"}));
		CHECK_FALSE(service::matches(item, {"all", "all", "normal", "all"}));
		item.hard = false;
		CHECK(service::matches(item, {"Hepit", "Capture", "Normal", "all"}));
		CHECK_FALSE(service::matches(item, {"all", "all", "all", "Meso"}));
	}

	TEST_CASE("Accepted collection cards separate ownership, set completion, and both sides of a listing")
	{
		auto art = take(Resources::open());
		Preferences prefs({}, 125);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent dims{1600, 900};
		w.resize(dims, 1, false);
		DesktopState data;
		auto facts = stock();
		facts->cursor = {10, 3};
		facts->stacks.push_back({"/relic", "Lith A1", "Relics", {}, {}, 3});
		data.arsenal.value = facts;
		auto tree = w.compose();
		compute::Executor pool(3);
		ui::Surface surface(dims);
		auto buffer = take(paint::Buffer::allocate(dims));
		session::Controls controls(w);
		controls.attach(&tree);
		auto now = ui::Time::clock::now();
		auto render = [&]
		{
			w.publish(data);
			now += std::chrono::milliseconds(300);
			compute::Graph graph;
			auto target = take(surface.draw(
				graph, std::move(buffer), take(tree.update()), {dims.width, dims.height}, art.fonts, {.time = now}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			controls.presented(surface.input());
			buffer = std::move(frame).release();
		};
		auto cells = [&](double height, bool square)
		{
			std::vector<ui::Rect> hits;
			auto& model = w.collection(w.navigation->page());
			REQUIRE(model.catalog());
			REQUIRE(model.catalog()->rows->size() == 1);
			// Even the first frame after switching pages must publish the new grid.
			CAPTURE(unsigned(w.navigation->page()));
			CAPTURE(model.filter->category);
			REQUIRE(model.accepted.visibleItems);
			auto regions = surface.accepted()->input_regions();
			auto area = std::ranges::find_if(regions, [&](ui::Rect box)
				{ return box.height == doctest::Approx(model.accepted.viewport) && box.width > 500; });
			REQUIRE(area != regions.end());
			auto rect = *area;
			for (double y = rect.y; y < rect.y + 170; y += 12)
				for (double x = rect.x; x < rect.right(); x += 12)
				{
					auto hit = surface.accepted()->pick({x, y}).control;
					if (!hit || hit->visible.height != doctest::Approx(height * w.screen->scale)) continue;
					if ((hit->visible.width == doctest::Approx(hit->visible.height)) != square) continue;
					if (!std::ranges::contains(hits, hit->visible)) hits.push_back(hit->visible);
				}
			return hits;
		};
		auto green = [&](ui::Rect box)
		{
			auto color = buffer.pixels()[int(box.y + box.height / 2) * buffer.stride() + int(box.x + box.width / 2)];
			return ((color >> 8) & 255) > (color & 255);
		};
		auto click = [&](ui::Rect box)
		{
			ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
			for (auto phase :
				{session::Pointer::Phase::move, session::Pointer::Phase::press, session::Pointer::Phase::release})
				REQUIRE(
					controls.deliver(surface.input(), session::Pointer{phase, point, ui::PointerButton::primary}, now));
			render();
		};
		auto planner = std::make_shared<service::RelicSelection>();
		planner->observed = planner->planner = true;
		auto& family = planner->items.emplace_back();
		family.item = "lith";
		family.name = "Lith A1 Relic";
		for (unsigned i = 0; i < 3; ++i)
		{
			auto& reward = family.rewards.emplace_back();
			reward.name = "Blade " + std::to_string(i);
			reward.item = "part-" + std::to_string(i);
			reward.owned = i;
			reward.required = 2;
			reward.equipment_complete = i == 0;
		}
		data.relics.value = planner;
		w.drops(Family::all);
		w.collection(Page::relics).edit([](Filter& f) { f.search = "Blade"; });
		render();
		auto rewards = cells(37, true);
		REQUIRE(rewards.size() == 3);
		CHECK_FALSE(green(rewards[0]));
		CHECK(green(rewards[1]));
		CHECK(green(rewards[2]));
		auto unknown = std::make_shared<service::RelicSelection>(*planner);
		unknown->observed = false;
		for (auto& reward : unknown->items.front().rewards) reward.equipment_complete.reset();
		data.relics.value = unknown;
		render();
		CHECK_FALSE(green(rewards[1]));
		w.select(Page::inventory);
		auto select = [&](unsigned category, service::AppraisalScope scope, service::Appraisals::Row value)
		{
			w.collection(Page::inventory).edit([&](Filter& f) { f.category = category; });
			auto page = std::make_shared<service::Appraisals>(facts->cursor, scope, std::vector{value});
			data.appraisals.value = page;
			data.estimates.clear();
			data.estimates.emplace(
				value.item, std::shared_ptr<service::Appraisals::Row const>(page, &page->items.front()));
			++data.valuation_revision;
			render();
		};
		service::Appraisals::Row relic;
		relic.item = "/relic";
		relic.slug = "lith_a1_relic";
		relic.subtype = "radiant";
		relic.platinum = 15;
		relic.bid = 6;
		select(1, service::AppraisalScope::stacks, relic);
		auto quotes = cells(35, false);
		REQUIRE(quotes.size() == 2);
		click(quotes[0]);
		REQUIRE(w.demand().market->book);
		CHECK(w.book_side() == service::OrderSide::sell);
		CHECK(w.demand().market->book->slug == relic.slug);
		CHECK(w.demand().market->book->variant.subtype == "radiant");
		click(quotes[1]);
		CHECK(w.book_side() == service::OrderSide::buy);
		CHECK(w.demand().market->book->variant.subtype == "radiant");
		service::Appraisals::Row set;
		set.item = facts->items.front().id;
		set.slug = "set";
		set.sets = 0;
		set.components = {{"/bp", "blueprint", "Blueprint", "", 1, 1}, {"/blade", "blade", "Blade", "", 2, 1}};
		select(5, service::AppraisalScope::sets, set);
		auto parts = cells(35, true);
		REQUIRE(parts.size() == 2);
		CHECK(green(parts[0]));
		CHECK_FALSE(green(parts[1]));
		click(parts[0]);
		CHECK(w.demand().market->book->slug == "blueprint");
		CHECK(w.book_side() == service::OrderSide::buy);
		click(parts[1]);
		CHECK(w.demand().market->book->slug == "blade");
		CHECK(w.book_side() == service::OrderSide::sell);
		quotes = cells(35, false);
		REQUIRE(quotes.size() == 1);
		click(quotes[0]);
		CHECK(w.demand().market->book->slug == "set");
		CHECK(w.book_side() == service::OrderSide::sell);
	}

	ui::Control focused_button(ui::Interaction const& input)
	{
		REQUIRE(input.keyboard_focus());
		auto button = *input.focus();
		auto box = button.visible;
		REQUIRE_FALSE(box.empty());
		auto hit = input.accepted()->pick({box.x + box.width / 2, box.y + box.height / 2});
		REQUIRE(hit.control);
		CHECK(hit.control->target == button.target);
		return button;
	}

	TEST_CASE("Mounted pickers confirm only accepted choices and return to their invoker")
	{
		auto art = take(Resources::open());
		Preferences prefs({}, 125);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent dims{1200, 800};
		w.resize(dims, 1, false);
		DesktopState data;
		data.notifications.value = std::make_shared<service::Notifications>(
			service::Notifications{{31, 4}, service::Mode::session, {{"all", "Capture", "all", "lith"}}});
		w.publish(data);
		auto tree = w.compose();
		compute::Executor pool(3);
		ui::Surface surface(dims);
		auto buffer = take(paint::Buffer::allocate(dims));
		session::Controls controls(w);
		controls.attach(&tree);
		auto& input = surface.input();
		auto time = ui::Time::clock::now();
		auto present = [&]
		{
			w.publish(data);
			time += std::chrono::milliseconds(250);
			compute::Graph graph;
			auto target = take(surface.draw(graph, std::move(buffer), take(tree.update(time)),
				{dims.width, dims.height}, art.fonts, {.time = time}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			controls.presented(input);
			buffer = std::move(frame).release();
		};
		using enum session::Key::Code;
		auto press = [&](session::Key::Code code, bool repeat = false)
		{
			REQUIRE(controls.deliver(input, session::Key{code, 0, "", true, false, false, false, repeat}, time));
		};
		auto focused = [&]
		{
			return focused_button(input);
		};

		SUBCASE("Sidebar pointer and keyboard activation hand off to Foundry search and Settings refresh")
		{
			data.arsenal.value = stock();
			w.select(Page::mastery);
			present();
			for (bool keyboard : {false, true})
			{
				CAPTURE(keyboard);
				auto activate = [&](unsigned tabs, double y)
				{
					if (keyboard)
					{
						// Shift+F6 from the page lands on the player badge.
						REQUIRE(controls.deliver(input, session::Key{section, 0, "", true, true}, time));
						for (unsigned i = 0; i < tabs; ++i) press(tab);
						press(enter);
					}
					else
					{
						auto scale = w.screen->scale;
						for (auto phase : {session::Pointer::Phase::move, session::Pointer::Phase::press,
								 session::Pointer::Phase::release})
							REQUIRE(controls.deliver(input,
								session::Pointer{phase, {58 * scale, y * scale}, ui::PointerButton::primary}, time));
					}
					present();
					present();
				};
				activate(1, 172);
				REQUIRE(w.navigation->page() == Page::foundry);
				REQUIRE(controls.editor());
				auto& m = w.collection(Page::foundry);
				CHECK(*controls.editor() == m.searchEditor);
				REQUIRE(controls.deliver(input, session::Key{other, 'a', "a", true}, time));
				present();
				CHECK(m.filter->search == (keyboard ? "aa" : "a"));

				activate(7, dims.height / w.screen->scale - 32);
				REQUIRE(w.navigation->page() == Page::settings);
				CHECK_FALSE(controls.editor());
				REQUIRE(w.settingsRefresh());
				w.banner.set("Refresh pending");
				press(enter);
				CHECK(w.banner().empty());
			}
		}

		SUBCASE("Cached missions remain visible but an expired row cannot finish a tier jump")
		{
			data.disconnected = "Service disconnected";
			data.notifications = {};
			data.fissures.value = std::make_shared<service::Fissures>(
				service::Fissures{{31, 6}, {{"one", "Lith", "Capture", "Hepit (Void)", "A", future_expiry_ms, false}}});
			w.navigate([](Navigation& n) { n.show(Rail::activity); });
			present();
			present();
			auto regions = input.accepted()->inspect();
			REQUIRE(std::ranges::find(regions, "rail.cached", &ui::RegionBounds::name) != regions.end());
			auto list = std::ranges::find(regions, "rail.missions", &ui::RegionBounds::name);
			REQUIRE(list != regions.end());
			ui::Point point{list->visible.x + 30 * w.screen->scale, list->visible.y + 30 * w.screen->scale};
			using Phase = session::Pointer::Phase;
			REQUIRE(controls.deliver(input, session::Pointer{Phase::press, point, ui::PointerButton::primary}, time));
			REQUIRE(input.captured().control);
			auto tier = input.captured().control->target;
			data.fissures.value = std::make_shared<service::Fissures>(service::Fissures{{31, 6}, {}});
			present();
			CHECK_FALSE(input.accepted()->locate(tier).control);
			REQUIRE(controls.deliver(input, session::Pointer{Phase::release, point, ui::PointerButton::primary}, time));
			CHECK(w.navigation->page() == Page::foundry);
			CHECK(w.navigation->drawer());
			data.disconnected = {};
			present();
			regions = input.accepted()->inspect();
			CHECK(std::ranges::find(regions, "rail.cached", &ui::RegionBounds::name) == regions.end());
		}

		SUBCASE("Inventory restores an unavailable sort across tabs until another field is chosen")
		{
			auto facts = stock();
			facts->stacks = {{"a", "Alpha", "Components", {}, {}, 2}, {"b", "Beta", "Components", {}, {}, 1}};
			data.arsenal.value = facts;
			auto sets = std::make_shared<service::Appraisals>();
			sets->arsenal = facts->cursor;
			sets->scope = service::AppraisalScope::sets;
			data.appraisals.value = sets;
			for (unsigned i = 0; i < 2; ++i)
			{
				auto row = std::make_shared<service::Appraisals::Row>();
				row->item = facts->items[i].id;
				row->sets = i == 0 ? 1 : 0;
				row->components = {{"a", "alpha", "Alpha", "", 1, 1}, {"b", "beta", "Beta", "", 1, 1u - i}};
				data.estimates.emplace(row->item, row);
			}
			w.select(Page::inventory);
			auto& m = w.collection(Page::inventory);
			m.edit([](Filter& f) { f.descending = true; });
			present();
			auto category = [&](unsigned index)
			{
				std::vector<ui::Rect> tabs;
				for (auto& region : input.accepted()->inspect())
					if (region.name == "page.category") tabs.push_back(region.visible);
				std::ranges::sort(tabs, {}, &ui::Rect::x);
				REQUIRE(tabs.size() == categories(Page::inventory).size());
				auto box = tabs.at(index);
				ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
				using Phase = session::Pointer::Phase;
				for (auto phase : {Phase::move, Phase::press, Phase::release})
					REQUIRE(controls.deliver(input, session::Pointer{phase, point, ui::PointerButton::primary}, time));
				present();
				present();
				REQUIRE(m.filter->category == index);
				CHECK(m.filter->descending);
			};
			auto open = [&](Sort expected)
			{
				m.sortButton.set(true);
				present();
				press(enter);
				present();
				REQUIRE(m.sortFocus() == expected);
			};
			category(5);
			open(Sort::name);
			press(end);
			present();
			press(enter);
			present();
			CHECK(m.filter->sort == Sort::completion);
			category(0);
			REQUIRE(m.catalog()->rows->size() == 2);
			CHECK(m.catalog()->rows->front().name() == "Beta");
			open(Sort::name);
			press(escape);
			present();
			category(5);
			REQUIRE(m.catalog()->rows->size() == 2);
			CHECK(m.catalog()->rows->front().id() == "Tool 0");
			open(Sort::completion);
			press(escape);
			present();
			category(0);
			open(Sort::name);
			press(down);
			present();
			press(enter);
			present();
			CHECK(m.catalog()->rows->front().name() == "Alpha");
			category(5);
			CHECK(m.filter->sort == Sort::amount);
			open(Sort::amount);
			press(escape);
		}

		SUBCASE("Inventory and Relics sort cursors are independent of the committed order")
		{
			for (auto page : {Page::inventory, Page::relics})
			{
				CAPTURE(page);
				w.select(page);
				auto& m = w.collection(page);
				m.edit([](Filter& f) { f.sort = Sort::amount; });
				m.sortButton.set(true);
				present();
				auto regions = input.accepted()->inspect();
				auto sort = std::ranges::find(regions, "page.sort", &ui::RegionBounds::name);
				REQUIRE(sort != regions.end());
				CHECK(focused().visible == sort->visible);
				auto trigger = focused().target;
				press(enter);
				present();
				REQUIRE(w.capture_keyboard());
				CHECK_FALSE(m.sortButton());
				CHECK(m.sortFocus() == Sort::amount);
				auto chosen = focused();
				CHECK(chosen.target != trigger);
				press(down, true);
				present();
				CHECK(m.sortFocus() == Sort::platinum);
				CHECK(focused().visible.y > chosen.visible.y);
				REQUIRE(controls.deliver(input, session::Key{home, 0, "", true, false, true}, time));
				press(enter, true);
				CHECK(m.sortFocus() == Sort::platinum);
				CHECK(m.filter->sort == Sort::amount);
				CHECK_FALSE(m.filter->descending);
				press(escape);
				present();
				CHECK_FALSE(w.capture_keyboard());
				CHECK(focused().target == trigger);
				press(space);
				present();
				CHECK(m.sortFocus() == Sort::amount);
				press(end);
				present();
				auto last = page == Page::inventory ? Sort::ratio : Sort::ducat_gain;
				CHECK(m.sortFocus() == last);
				press(down, true);
				press(page == Page::inventory ? enter : space);
				present();
				CHECK_FALSE(w.menu());
				CHECK(m.filter->sort == last);
				CHECK(m.filter->descending == (page == Page::relics));
				CHECK(focused().target == trigger);
				m.edit([](Filter& f) { f.descending = !f.descending; });
				present();
				press(enter);
				present();
				CHECK(m.sortFocus() == last);
				press(enter);
				present();
				CHECK(m.filter->descending == (page == Page::inventory));
				CHECK(focused().target == trigger);
				press(enter);
				present();
				press(home);
				present();
				CHECK(m.sortFocus() == Sort::name);
				press(tab);
				present();
				CHECK(m.filter->sort == last);
				CHECK(focused().target == trigger);
				press(enter);
				present();
				ui::Point over{chosen.visible.x + 10, chosen.visible.y + 10};
				REQUIRE(controls.deliver(input, session::Pointer{session::Pointer::Phase::move, over}, time));
				present();
				CHECK(m.sortFocus() == Sort::amount);
				CHECK(focused().visible == chosen.visible);
				press(up);
				present();
				CHECK(m.sortFocus() == Sort::name);
				REQUIRE(controls.deliver(input, session::KeyboardFocus{false}, time));
				present();
				CHECK_FALSE(w.menu());
				CHECK_FALSE(input.focus());
				CHECK_FALSE(m.sortButton());
				if (page == Page::inventory)
				{
					m.sortButton.set(true);
					present();
					press(space);
					present();
					REQUIRE(w.menu());
					m.edit(
						[](Filter& f)
						{
							f.category = 2;
							f.sort = Sort::name;
						});
					present();
					CHECK_FALSE(w.menu());
					CHECK_FALSE(input.focus());
					CHECK(m.filter->sort == Sort::name);
				}
			}
		}

		SUBCASE("A long location menu reveals its cursor and unwinds before the drawer")
		{
			w.navigate([](Navigation& n) { n.show(Rail::activity); });
			w.add_rule();
			present();
			present();
			REQUIRE(w.navigation->drawer());
			AlertInvoker invoker{AlertField::location, 1};
			w.alertButton.set(invoker);
			present();
			auto trigger = focused().target;
			press(enter);
			present();
			REQUIRE(w.alert_open());
			auto first = focused();
			press(end);
			press(enter);
			REQUIRE(w.alert_open());
			CHECK(w.rule_rows()[1].location == "all");
			present();
			present();
			auto last = focused();
			CHECK(last.target != first.target);
			auto viewport = input.accepted()->locate(last.target).scroll;
			REQUIRE(viewport);
			CHECK(viewport->offset > 0);
			CHECK(last.visible.height == doctest::Approx(AlertChoice::line * w.screen->scale));
			CHECK(last.visible.bottom() == doctest::Approx(viewport->viewport.bottom()));
			ui::Point over{last.visible.x + 5, last.visible.y + 5};
			REQUIRE(controls.deliver(input, session::Wheel{over, -viewport->maximum, false}, time));
			present();
			CHECK_FALSE(input.accepted()->locate(last.target).control);
			press(enter);
			REQUIRE(w.alert_open());
			CHECK(w.rule_rows()[1].location == "all");
			press(down, true); // At the boundary, re-reveal the same cursor.
			present();
			present();
			CHECK(focused().target == last.target);
			press(space);
			present();
			CHECK_FALSE(w.menu());
			REQUIRE(w.rules());
			CHECK(w.rule_rows()[0].location == "all");
			CHECK(w.rule_rows()[1].location == "Zariman");
			CHECK_FALSE(w.policy_busy());
			CHECK(focused().target == trigger);
			auto draft = w.rules();
			w.alert_scroll.set(0);
			press(enter);
			present();
			present();
			REQUIRE(w.alert_open());
			CHECK(focused().visible == last.visible);
			press(home);
			present();
			present();
			CHECK(focused().visible == first.visible);
			press(escape);
			present();
			CHECK(w.rules() == draft);
			CHECK(w.navigation->drawer());
			CHECK(focused().target == trigger);
			press(enter);
			present();
			present();
			REQUIRE(w.alert_open());
			data.notifications.value = std::make_shared<service::Notifications>(
				service::Notifications{{31, 5}, service::Mode::off, {{"all", "Capture", "all", "lith"}}});
			present();
			CHECK_FALSE(w.menu());
			CHECK_FALSE(w.rules());
			CHECK_FALSE(input.focus());
			CHECK_FALSE(w.alertButton());
			press(escape);
			CHECK_FALSE(w.navigation->drawer());
		}
	}

	TEST_CASE("The mounted desktop keeps accepted menu identity and restores page-local scrolling")
	{
		auto art = take(Resources::open());
		Preferences prefs({}, 125);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent dims{1600, 900};
		w.resize(dims, 1, false);
		DesktopState data;
		data.arsenal.value = stock();
		data.notifications.value = std::make_shared<service::Notifications>(
			service::Notifications{{31, 4}, service::Mode::session, {{"all", "Capture", "all", "lith"}}});
		w.publish(data);
		auto tree = w.compose();
		compute::Executor pool(3);
		ui::Surface surface(dims);
		auto buffer = take(paint::Buffer::allocate(dims));
		session::Controls controls(w);
		controls.attach(&tree);
		auto time = ui::Time::clock::now();
		auto render = [&](int elapsed = 250)
		{
			w.publish(data);
			time += std::chrono::milliseconds(elapsed);
			compute::Graph graph;
			auto target = take(surface.draw(graph, std::move(buffer), take(tree.update(time)),
				{dims.width, dims.height}, art.fonts, {.time = time}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			controls.presented(surface.input());
			buffer = std::move(frame).release();
		};
		auto click = [&](double x, double y, ui::PointerButton button = ui::PointerButton::primary)
		{
			auto scale = w.screen->scale;
			for (auto phase :
				{session::Pointer::Phase::move, session::Pointer::Phase::press, session::Pointer::Phase::release})
				REQUIRE(controls.deliver(
					surface.input(), session::Pointer{phase, {x * scale, y * scale}, button}, ui::Time::clock::now()));
		};
		render();
		auto area = surface.accepted()->scroll_at({400, 260});
		REQUIRE(area);
		CHECK(area->maximum > 0);
		using Code = session::Key::Code;
		auto key = [&](session::Key k)
		{
			REQUIRE(controls.deliver(surface.input(), k, ui::Time::clock::now()));
		};
		auto press = [&](Code code)
		{
			key({code, 0, "", true});
		};
		auto& input = surface.input();
		auto& foundry = w.collection(Page::foundry);
		auto scroll = [&](Code code)
		{
			press(code);
			REQUIRE(controls.moving());
			controls.tick(ui::Time::clock::now() + std::chrono::seconds(1));
			render();
		};
		scroll(Code::page_down);
		CHECK(foundry.offset() == doctest::Approx(area->viewport.height * .8));
		scroll(Code::page_up);
		CHECK(foundry.offset() == 0);
		scroll(Code::down);
		CHECK(foundry.offset() == doctest::Approx(48 * w.screen->scale));
		press(Code::end);
		render();
		CHECK(foundry.offset() == doctest::Approx(area->maximum));
		press(Code::home);
		render();
		CHECK(foundry.offset() == 0);
		press(Code::section);
		REQUIRE(input.keyboard_focus());
		auto rail = input.focus()->target;
		CHECK(input.focus()->visible.x > area->viewport.right());
		press(Code::page_down);
		CHECK_FALSE(controls.moving());
		press(Code::section);
		REQUIRE(input.keyboard_focus());
		CHECK(input.focus()->visible.y < 40);
		key({Code::section, 0, "", true, true});
		REQUIRE(input.keyboard_focus());
		CHECK(input.focus()->target == rail);
		key({Code::other, 'f', "", true, false, true});
		render();
		REQUIRE(surface.moving());
		render(50);
		REQUIRE(controls.editor());
		render();
		REQUIRE(input.focus());
		auto initial_width = input.focus()->visible.width;
		CHECK(initial_width == doctest::Approx(144 * w.screen->scale));
		key({Code::other, 'a', "a", true});
		press(Code::end);
		render();
		CHECK(foundry.filter->search == "a");
		CHECK(foundry.offset() == 0);
		press(Code::escape);
		render();
		CHECK(foundry.filter->search == "a");
		CHECK_FALSE(controls.editor());
		key({Code::other, 'f', "", true, false, true});
		render();
		REQUIRE(controls.editor());
		CHECK(controls.editor()->selected() == "a");
		key({Code::other, 0, "a very long search term that should expand to fit", true});
		render();
		REQUIRE(input.focus());
		auto field = input.focus()->visible;
		CHECK(field.width > initial_width);
		auto toolbar = surface.accepted()->inspect();
		auto last_tab = std::ranges::find_if(
			toolbar.rbegin(), toolbar.rend(), [](auto const& region) { return region.name == "page.category"; });
		REQUIRE(last_tab != toolbar.rend());
		CHECK(field.x == doctest::Approx(last_tab->visible.right() + (10 + 32) * w.screen->scale));
		click(field.right() / w.screen->scale + 16, (field.y + field.height / 2) / w.screen->scale);
		render();
		CHECK(foundry.filter->search.empty());
		CHECK(controls.editor());
		press(Code::escape);
		render();
		render();
		foundry.filterButton.set(true);
		render();
		auto trigger = focused_button(input);
		auto filterButton = trigger.visible;
		click((filterButton.x + filterButton.width / 2) / w.screen->scale,
			(filterButton.y + filterButton.height / 2) / w.screen->scale);
		render();
		REQUIRE(w.capture_keyboard());
		REQUIRE(w.menu());
		REQUIRE(std::holds_alternative<FilterSheet>(w.menu()->subject));
		auto filters = std::get<FilterSheet>(w.menu()->subject);
		CHECK(filters.page == Page::foundry);
		CHECK(foundry.filterFocus() == FilterSheet::first);
		auto first = focused_button(input);
		CHECK(first.target != trigger.target);
		CHECK_FALSE(w.filter_available(Facet::mastery));
		press(Code::right);
		render();
		CHECK(focused_button(input).visible.x > first.visible.x);
		press(Code::enter);
		render();
		CHECK(foundry.filter->options[unsigned(Facet::prime)] == false);
		CHECK(foundry.active_filters(Page::foundry) == 1);
		press(Code::space);
		render();
		CHECK(foundry.active_filters(Page::foundry) == 0);
		press(Code::end);
		CHECK(foundry.filterFocus() == FilterSheet::choice(9, false));
		press(Code::enter); // The last row is not in the accepted viewport yet.
		CHECK(foundry.active_filters(Page::foundry) == 0);
		render();
		CHECK(foundry.filterFocus() == FilterSheet::choice(9, false));
		render();
		CHECK(foundry.filterScroll() > 0);
		CHECK(foundry.filterFocus() == FilterSheet::choice(9, false));
		auto last = focused_button(input);
		auto viewport = input.accepted()->locate(last.target).scroll;
		REQUIRE(viewport);
		CHECK(last.visible.height == doctest::Approx(32 * w.screen->scale));
		CHECK(last.visible.bottom() <= viewport->viewport.bottom());
		CHECK(viewport->offset == doctest::Approx(viewport->maximum));
		press(Code::tab);
		render();
		CHECK(foundry.filterFocus() == FilterSheet::close);
		key({Code::tab, 0, "", true, true});
		render();
		CHECK(focused_button(input).target == last.target);
		for (unsigned i : {8u, 7u, 6u, 4u})
		{
			press(Code::up);
			render();
			CHECK(foundry.filterFocus() == FilterSheet::choice(i, false));
		}
		press(Code::enter);
		render();
		CHECK(foundry.filter->options[unsigned(Facet::ready)] == false);
		press(Code::end);
		render();
		CHECK(foundry.filterFocus() == FilterSheet::choice(10, true));
		press(Code::space);
		render();
		render();
		CHECK(foundry.active_filters(Page::foundry) == 0);
		CHECK(foundry.filterScroll() == 0);
		CHECK(focused_button(input).target == first.target);
		press(Code::escape);
		render();
		CHECK_FALSE(w.menu());
		CHECK(foundry.filterButton());
		CHECK(focused_button(input).target == trigger.target);
		press(Code::enter);
		render();
		REQUIRE(w.capture_keyboard());
		click(58, 90);
		render();
		CHECK_FALSE(w.menu());
		CHECK(w.navigation->page() == Page::foundry);
		CHECK(focused_button(input).target == trigger.target);
		press(Code::space);
		render();
		render();
		REQUIRE(w.menu());
		key({Code::other, 'f', "", true, false, true});
		render();
		render();
		CHECK_FALSE(w.menu());
		CHECK_FALSE(foundry.filterButton());
		REQUIRE(controls.editor() == foundry.searchEditor);
		press(Code::escape);
		render();
		render();
		auto restored = surface.accepted()->scroll_at({400, 260});
		REQUIRE(restored);
		CHECK(restored->viewport == area->viewport);
		click(1120, 244);
		render();
		REQUIRE(w.capture_keyboard());
		auto bell = w.menu()->anchor;
		CHECK(bell.x <= 1120);
		CHECK(bell.right() > 1120);
		CHECK(bell.y <= 244);
		CHECK(bell.bottom() > 244);
		REQUIRE(std::get<AlertChoice>(w.menu()->subject).highlight() == 1);
		press(session::Key::Code::down);
		render();
		CHECK(std::get<AlertChoice>(w.menu()->subject).highlight() == 2);
		press(session::Key::Code::escape);
		render();
		CHECK_FALSE(w.menu());
		CHECK_FALSE(w.policy_busy());
		auto lifetime = focused_button(input).target;
		click(1120, 244);
		render();
		REQUIRE(w.capture_keyboard());
		auto box = std::get<AlertChoice>(w.menu()->subject).placement(w.menu()->anchor, {1280, 720});
		click(box.x + 25, box.y + 4 + 1.5 * AlertChoice::line);
		render();
		CHECK_FALSE(w.menu());
		CHECK(w.banner().empty());
		CHECK(focused_button(input).target == lifetime);
		click(1120, 244);
		render();
		REQUIRE(w.capture_keyboard());
		click(58, 210);
		render();
		CHECK_FALSE(w.menu());
		CHECK(w.navigation->page() == Page::foundry);
		CHECK(w.policy->value->mode == service::Mode::session);
		CHECK(focused_button(input).target == lifetime);
		auto parts = stock();
		auto& slots = parts->items.front().components;
		slots[0] = {"/blade", "Blade", "", "", 1, 1, 0, 1, {"/blade_bp"}, .2, true, true};
		slots[1] = {"/blade", "Blade", "", "", 1, 1, 0, 0, {"/blade_bp"}, .2, true, true};
		data.arsenal.value = parts;
		render();
		auto scale = w.screen->scale;
		auto y = area->viewport.y / scale + 85;
		{
			auto regions = surface.accepted()->inspect();
			auto card = std::ranges::find(regions, "page.card", &ui::RegionBounds::name);
			REQUIRE(card != regions.end());
			auto r = card->visible;
			click((r.right() - 8) / scale, (r.bottom() - 8) / scale, ui::PointerButton::secondary);
			render();
			REQUIRE(w.menu());
			REQUIRE(std::holds_alternative<ItemActions>(w.menu()->subject));
			auto& actions = std::get<ItemActions>(w.menu()->subject);
			CHECK(actions.item.id == "Tool 0");
			CHECK_FALSE(actions.ingredient);
			press(Code::escape);
			render();
			CHECK_FALSE(w.menu());
		}
		std::vector<ui::Rect> targets;
		for (auto x = area->viewport.x; x < area->viewport.right() && targets.size() < 2; x += 6)
		{
			auto pick = surface.accepted()->pick({x, y * scale});
			if (!pick.control) continue;
			auto box = pick.control->visible;
			if (box.width == doctest::Approx(39 * scale) && (targets.empty() || targets.back() != box))
				targets.push_back(box);
		}
		REQUIRE(targets.size() == 2);
		auto hit_part = [&](unsigned i, ui::PointerButton button)
		{
			auto r = targets[i];
			click((r.x + r.width / 2) / scale, (r.y + r.height / 2) / scale, button);
			render();
		};
		hit_part(0, ui::PointerButton::primary);
		CHECK_FALSE(w.menu());
		REQUIRE(w.demand().market->book);
		CHECK(w.demand().market->book->component == "/blade");
		CHECK(w.book_side() == service::OrderSide::buy);
		hit_part(1, ui::PointerButton::primary);
		CHECK(w.book_side() == service::OrderSide::sell);
		hit_part(1, ui::PointerButton::secondary);
		REQUIRE(w.menu());
		CHECK(std::get<ItemActions>(w.menu()->subject).ingredient->occurrence == 1);
		auto changed = std::make_shared<service::Arsenal>(*parts);
		changed->items.front().components.back().blueprints = 4;
		data.arsenal.value = changed;
		render();
		REQUIRE(w.menu());
		CHECK(std::get<ItemActions>(w.menu()->subject).ingredient->blueprints == 4);
		press(Code::enter);
		render();
		CHECK(w.favorite("/blade"));
		REQUIRE(w.menu());
		press(Code::down);
		press(Code::enter);
		render();
		render();
		CHECK_FALSE(w.menu());
		CHECK(foundry.filter->search == "Blade");
		REQUIRE(controls.editor());
		CHECK(controls.editor()->selected() == "Blade");
		REQUIRE(foundry.catalog()->rows->size() == 1);
		CHECK(foundry.catalog()->rows->front().highlighted_parts == 3);
		press(Code::escape);
		foundry.edit([](Filter& f) { f.search.clear(); });
		render();
		render();
		click(targets[0].x / scale + 8, targets[0].bottom() / scale - 7, ui::PointerButton::secondary);
		render();
		REQUIRE(w.menu());
		CHECK(std::get<ItemActions>(w.menu()->subject).ingredient->occurrence == 0);
		data.arsenal.value = stock();
		render();
		CHECK_FALSE(w.menu());
		w.navigate([](Navigation& n) { n.show(Rail::activity); });
		render();
		click((area->viewport.x / w.screen->scale) + 65, (area->viewport.y / w.screen->scale) + 78,
			ui::PointerButton::secondary);
		render();
		REQUIRE(w.menu().has_value());
		auto menu = *w.menu();
		REQUIRE(std::holds_alternative<ItemActions>(menu.subject));
		CHECK(std::get<ItemActions>(menu.subject).item.id == "Tool 0");
		auto fresh = stock();
		fresh->items.erase(fresh->items.begin());
		data.arsenal.value = std::move(fresh);
		render();
		CHECK(w.menu() == menu);
		click(65, 215);
		render();
		CHECK_FALSE(w.menu().has_value());
		CHECK(w.navigation->page() == Page::foundry);
		auto& f = w.collection(Page::foundry);
		f.offset.set(180);
		render();
		click(58, 90);
		render();
		CHECK(w.navigation->page() == Page::mastery);
		CHECK_FALSE(f.catalog());
		click(58, 172);
		render();
		CHECK(w.navigation->page() == Page::foundry);
		CHECK(f.offset() == 180);
		auto pageBounds = surface.accepted()->scroll_at({400, 350});
		REQUIRE(pageBounds);
		w.navigate(
			[](Navigation& n)
			{
				n.toggle_left();
				n.toggle_right();
			});
		render();
		REQUIRE(tree.animating());
		render(85);
		auto halfway = surface.accepted()->scroll_at({400, 350});
		REQUIRE(halfway);
		CHECK(halfway->viewport.x < pageBounds->viewport.x);
		CHECK_FALSE(w.demand().activity);
		render();
		auto wide = surface.accepted()->scroll_at({400, 350});
		REQUIRE(wide);
		CHECK(wide->viewport.x < halfway->viewport.x);
		CHECK(wide->viewport.width > pageBounds->viewport.width);
		CHECK_FALSE(tree.animating());
		CHECK_FALSE(surface.moving());
		w.navigate(
			[](Navigation& n)
			{
				n.toggle_left();
				n.toggle_right();
			});
		render();
		render();
		CHECK(w.demand().activity);
		w.select(Page::relics);
		render();
		click(258, 150);
		CHECK(w.demand().squad_size == 2);
		render();
		click(760, 150);
		render();
		REQUIRE(w.menu());
		auto anchor = w.menu()->anchor;
		click(anchor.x + 20, anchor.bottom() + 4 + 21 + 4 * 30);
		auto& planner = w.collection(Page::relics);
		CHECK_FALSE(w.menu());
		CHECK(planner.filter->sort == Sort::missing);
		CHECK(planner.filter->descending);
		render();
		click(760, 150);
		render();
		REQUIRE(w.menu());
		click(58, 210);
		CHECK_FALSE(w.menu());
		CHECK(w.navigation->page() == Page::relics);
		CHECK(planner.filter->sort == Sort::missing);
		render();
		CHECK(planner.sortButton());
		CHECK(focused_button(input).visible.x == doctest::Approx(anchor.x * w.screen->scale));
		for (auto page : {Page::market, Page::builds, Page::settings, Page::inventory})
		{
			w.select(page);
			render();
			CHECK(w.navigation->page() == page);
		}
		w.select(Page::settings);
		CHECK(w.demand().storage);
		data.storage.value =
			std::make_shared<service::ArtworkUsage const>(31, 8, 1024, std::nullopt, service::Game::warframe);
		data.thumbnails.value = std::make_shared<service::ArtworkUsage const>(0, 2, 512, std::nullopt);
		render();
		w.review_cleanup(data.storage.value);
		render();
		REQUIRE(w.cleanup() == data.storage.value);
		REQUIRE(w.navigation->layer() == Layer::modal);
		click(58, 90);
		CHECK(w.navigation->page() == Page::settings);
		CHECK(w.cleanup());
		press(Code::escape);
		render();
		CHECK_FALSE(w.cleanup());
		CHECK(w.navigation->layer() == Layer::none);
		w.review_cleanup(data.storage.value);
		data.storage = {};
		render();
		CHECK_FALSE(w.cleanup());
		w.review_cleanup(data.thumbnails.value);
		render();
		REQUIRE(w.cleanup() == data.thumbnails.value);
		data.storage.value =
			std::make_shared<service::ArtworkUsage const>(31, 0, 0, std::nullopt, service::Game::warframe);
		render();
		REQUIRE(w.cleanup() == data.thumbnails.value);
		data.thumbnails = {};
		render();
		CHECK_FALSE(w.cleanup());
		CHECK(w.navigation->layer() == Layer::none);
		w.select(Page::builds);
		render();
		click(528, 67);
		render();
		CHECK(w.planner.tab() == PlannerTab::equipment);
		auto builds = surface.accepted()->scroll_at({510, 380});
		REQUIRE(builds);
		REQUIRE(builds->maximum > 0);
		w.planner.equipment.list.set(120);
		render();
		click(672, 67);
		render();
		CHECK(w.planner.tab() == PlannerTab::discover);
		CHECK(w.planner.discover.list() == 0);
		click(528, 67);
		render();
		CHECK(w.planner.equipment.list() == 120);
		click(384, 67);
		render();
		CHECK(w.planner.tab() == PlannerTab::groups);
		auto group = std::make_shared<BuildGroup>();
		group->info = {"id", 1, "Planner", "/test", 1, {}};
		group->members.push_back({"A", "Example", "",
			{{"Galvanized Hell", "madurai", "mod-1", 10, 14, 7, "", "Rare", "galvanized", "", "Shotgun",
				"+110% Multishot\nOn Kill:\n+30% Multishot for 20s. Stacks up to 4x.", 10}}});
		w.planner.group.set(group);
		w.planner.selected.set("A");
		render();
		// Choose a mounted source rather than assuming a particular header or card height.
		for (double y = 200; y < 680 && !w.card(); y += 10)
			for (double x = 240; x < 1020 && !w.card(); x += 40)
			{
				auto pick = surface.accepted()->pick({x, y});
				if (pick.anchor) tree.pointer({}, false, pick.regions, pick.anchor);
			}
		REQUIRE(w.card());
		auto card = *w.card();
		CHECK(card.value.mod.cost == 14);
		CHECK(card.value.mod.effects.starts_with("+110%"));
		auto now = ui::Time::clock::now();
		(void)take(tree.update(now));
		(void)take(tree.update(now + std::chrono::milliseconds(200)));
		render();
		auto& r = card.anchor;
		auto expanded = surface.accepted()->pick({1.25 * (r.x + r.width / 2), 1.25 * (r.y - 24)});
		REQUIRE(expanded.anchor);
		CHECK(expanded.anchor->continuation);
		CHECK(expanded.anchor->action == card.source);
		tree.pointer({}, false);
		(void)take(tree.update(now + std::chrono::milliseconds(210)));
		(void)take(tree.update(now + std::chrono::milliseconds(370)));
		render();
		CHECK_FALSE(w.card());
		CHECK_FALSE(tree.deadline());

		auto gun = std::make_shared<BuildGroup>(*group);
		gun->layout = "primary";
		w.planner.group.set(gun);
		service::BuildStats values;
		values.target = "/test";
		values.rules = "Fixture";
		values.conditions = {{"weapon/bonus", 1, 0, true}};
		for (unsigned i = 0; i < 4; ++i)
			values.states.push_back({service::BuildStats::Mode(i), {{"multishot", 1.}}, {{0, 1, 100, 100}}});
		w.planner.analysis.set(std::make_shared<BuildAnalysis const>(std::move(values), 0));
		render();
		auto pill = [&](double width, unsigned ordinal = 0)
		{
			std::vector<ui::Rect> seen;
			for (double y = 260; y < 850; y += 10)
				for (double x = 230; x < 1030; x += 15)
				{
					auto pick = surface.accepted()->pick({x, y});
					if (!pick.control) continue;
					auto box = pick.control->visible;
					if (box.width != doctest::Approx(scale * width) || box.height != doctest::Approx(scale * 30) ||
						std::ranges::contains(seen, box))
						continue;
					seen.push_back(box);
					if (seen.size() != ordinal + 1) continue;
					click((box.x + box.width / 2) / scale, (box.y + box.height / 2) / scale);
					render();
					return;
				}
			FAIL("Missing planner action");
		};
		pill(92);
		CHECK(w.planner.page() == MemberPage::statistics);
		pill(94, 2);
		CHECK(w.planner.scenario() == 3);
		pill(153);
		CHECK(w.planner.analysis()->changed(w.planner.armor()));
		pill(106);
		CHECK(w.planner.page() == MemberPage::current);
		CHECK_FALSE(w.planner.busy());

		auto market = std::make_shared<service::MarketAccount>();
		market->cursor = {31, 1};
		market->account = "owner";
		market->name = "Tenno";
		market->orders = {{"one", "item", service::OrderSide::sell, 10, 4, true, 0, {}, {}, {}, 2, {}}};
		data.account.value = market;
		auto details = std::make_shared<OrderItems>();
		auto& named = (*details)["item"];
		named.slug = "test_mod";
		named.item.item_id = "item";
		named.item.name = "Test Mod";
		named.item.limits.rank = 10;
		data.order_items.value = details;
		w.select(Page::market);
		render();
		render();
		key({Code::other, 'f', "", true, false, true});
		render();
		REQUIRE(controls.editor() == w.orders.search);
		key({Code::other, 'z', "z", true});
		render();
		CHECK(w.orders.cards()->empty());
		press(Code::backspace);
		render();
		REQUIRE(w.orders.cards()->size() == 1);
		auto grid = surface.accepted()->scroll_at({440, 345});
		REQUIRE(grid);
		auto bounds = grid->viewport;
		auto factor = w.screen->scale;
		click(bounds.right() / factor - 122, bounds.y / factor + 14);
		render();
		REQUIRE(w.orders.selected().contains("one"));
		click(790, 109);
		render();
		REQUIRE(w.menu());
		REQUIRE(std::get<OrderMenuState>(w.menu()->subject).field == OrderField::bulk);
		press(Code::down);
		press(Code::down);
		press(Code::enter);
		render();
		REQUIRE(w.orders.proposal());
		CHECK(w.navigation->layer() == Layer::modal);
		press(Code::escape);
		render();
		CHECK_FALSE(w.orders.proposal());
		CHECK_FALSE(w.desktop.data().account_pending);
		click(bounds.x / factor + 90, bounds.y / factor + 86);
		render();
		REQUIRE(w.demand().market);
		REQUIRE(w.demand().market->book);
		CHECK(w.demand().market->book->slug == "test_mod");
		CHECK(w.lot_size() == 2);
		CHECK(w.variant().rank == 0);

		// A menu within a compact drawer dismisses before the drawer itself.
		w.select(Page::foundry);
		w.scale_to(175);
		w.navigate([](Navigation& n) { n.show(Rail::activity); });
		service::Fissures omnia{{31, 1}, {{"one", "Omnia", "Void Flood", "Everview Arc (Zariman)", "A", 1, false}}};
		data.fissures.value = std::make_shared<service::Fissures>(omnia);
		render();
		render();
		REQUIRE(w.navigation->drawer());
		auto edge = dims.width / w.screen->scale;
		press(Code::section);
		REQUIRE(input.keyboard_focus());
		CHECK(input.focus()->visible.x > dims.width / 2);
		press(Code::page_down);
		CHECK_FALSE(controls.moving());
		click(edge - 160, 244);
		render();
		REQUIRE(w.capture_keyboard());
		click(150, 230); // Empty gutter, not a control in the covered workspace.
		render();
		CHECK_FALSE(w.capture_keyboard());
		REQUIRE(w.navigation->drawer());
		// The last accepted frame can outlive its mission.
		click(edge - 170, 351);
		CHECK(w.navigation->page() == Page::foundry);
		REQUIRE(w.navigation->drawer());
		omnia.cursor.revision++;
		omnia.items.front().expiry_ms = future_expiry_ms;
		data.fissures.value = std::make_shared<service::Fissures>(omnia);
		render();
		click(edge - 170, 351);
		render();
		CHECK_FALSE(w.navigation->drawer());
		CHECK(w.navigation->page() == Page::relics);
		CHECK(w.navigation->family() == Family::all);
		CHECK(planner.filter->category == unsigned(Family::all));

		w.scale_to(200);
		w.select(Page::mastery);
		data.pending_prices = 2;
		render();
		render();
		auto regions = surface.accepted()->inspect();
		REQUIRE(std::ranges::find(regions, "mastery.prices.loading", &ui::RegionBounds::name) != regions.end());
		auto tabs = std::ranges::find(regions, "mastery.tabs", &ui::RegionBounds::name);
		REQUIRE(tabs != regions.end());
		auto strip = tabs->visible;
		for (unsigned index : {2u, 1u, 0u})
		{
			click((strip.x + (index + .5) * strip.width / 3) / w.screen->scale,
				(strip.y + strip.height / 2) / w.screen->scale);
			render();
			CHECK(w.collection(Page::mastery).summary_panel() == index);
		}
		data.pending_prices = 0;
		render();
		regions = surface.accepted()->inspect();
		CHECK(std::ranges::find(regions, "mastery.prices.loading", &ui::RegionBounds::name) == regions.end());
	}

	TEST_CASE("Cross-page selection replaces the family and rejects stale account writes")
	{
		Resources art;
		Preferences prefs;
		Workbench w(art, prefs, nullptr);
		w.resize({940, 670}, 1, false);
		w.drops(Family::vanguard);
		w.collection(Page::relics).edit([](Filter& f) { f.search = "Vanguard"; });
		w.select(Page::inventory);
		w.drops(*fissure_family("Omnia"));
		CHECK(w.demand().relic_family == "all");
		CHECK(w.collection(Page::relics).filter->search.empty());
		w.select(Page::mastery);
		w.collection(Page::mastery).edit([](Filter& f) { f.method = Method::relics; });
		CHECK_FALSE(w.demand().relic_family);
		ItemTarget material{"part", "Part", "part"};
		w.drops(Family::all, material, true);
		w.select_family(Family::lith);
		CHECK(w.navigation->reward() == material);
		CHECK(w.collection(Page::relics).filter->options[unsigned(Facet::owned)] == true);
		w.drops(Family::lith);
		CHECK_FALSE(w.collection(Page::relics).filter->options[unsigned(Facet::owned)].has_value());
		w.collection(Page::relics).edit([](Filter& f) { f.search = "Lith"; });
		w.select_family(Family::meso);
		CHECK(w.collection(Page::relics).filter->search == "Lith");
		w.drops(*fissure_family("Meso"));
		CHECK(w.collection(Page::relics).filter->search.empty());
		w.prices({"reward", "Part", "part"});
		REQUIRE(w.navigation->drawer());
		CHECK(w.navigation->page() == Page::relics);
		REQUIRE(w.demand().market->book);
		CHECK(w.demand().market->book->slug == "part");
		DesktopState data;
		auto account = std::make_shared<service::MarketAccount>();
		account->account = "a";
		account->cursor = {12, 9};
		auto& order = account->orders.emplace_back();
		order.id = "order";
		order.item = "part";
		order.side = service::OrderSide::sell;
		order.platinum = 1;
		order.quantity = 2;
		data.account.value = account;
		w.publish(data);
		auto old = order;
		++old.platinum;
		w.edit(old, Intent::save, "Part");
		CHECK(w.navigation->layer() == Layer::none);
		w.edit(order, Intent::save, "Part");
		REQUIRE(w.navigation->layer() == Layer::modal);
		auto refreshed = std::make_shared<service::MarketAccount>(*account);
		++refreshed->cursor.revision;
		data.account.value = refreshed;
		w.publish(data);
		w.submit();
		CHECK(w.validation().contains("changed"));
		CHECK_FALSE(w.desktop.data().account_pending);
		CHECK(w.navigation->layer() == Layer::modal);
		auto id = service::mutation_id();
		REQUIRE(id.contains(':'));
		CHECK(id.size() - id.find(':') == 33);
		CHECK(id != service::mutation_id());
	}

	TEST_CASE("Mounted planner search and Market rail feedback stay on their originating surface")
	{
		auto art = take(Resources::open());
		Preferences prefs({}, 125);
		Workbench w(art, prefs, nullptr);
		constexpr paint::Extent dims{1600, 900};
		w.resize(dims, 1, false);
		w.select(Page::builds);
		DesktopState data;
		data.arsenal.value = stock();
		auto tree = w.compose();
		compute::Executor pool(2);
		ui::Surface surface(dims);
		auto buffer = take(paint::Buffer::allocate(dims));
		session::Controls controls(w);
		controls.attach(&tree);
		auto time = ui::Time::clock::now();
		auto render = [&]
		{
			w.publish(data);
			time += std::chrono::milliseconds(250);
			compute::Graph graph;
			auto target = take(surface.draw(graph, std::move(buffer), take(tree.update(time)),
				{dims.width, dims.height}, art.fonts, {.time = time}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			controls.presented(surface.input());
			buffer = std::move(frame).release();
		};
		using Code = session::Key::Code;
		auto key = [&](session::Key k)
		{
			REQUIRE(controls.deliver(surface.input(), k, time));
		};
		auto find = [&]
		{
			key({Code::other, 'f', "", true, false, true});
			render();
			CHECK(w.navigation->rail() == Rail::activity);
			CHECK_FALSE(w.lookup.editing());
		};
		auto replace = [&](std::string const& before, std::string const& after)
		{
			find();
			REQUIRE(controls.editor());
			REQUIRE(surface.input().focus());
			CHECK(controls.editor()->selected() == before);
			key({Code::other, 0, after, true});
			render();
			key({Code::escape, 0, "", true});
			render();
			CHECK_FALSE(controls.editor());
		};
		SUBCASE("Build notes open only selected Overframe links in Discover and saved groups")
		{
			auto& m = w.planner;
			auto follow = [&](std::string_view expected)
			{
				render();
				CHECK(w.website.empty());
				auto regions = surface.accepted()->inspect();
				auto notes = std::ranges::find(regions, "build.notes", &ui::RegionBounds::name);
				REQUIRE(notes != regions.end());
				CHECK(notes->visible.height > 0);
				auto count = std::ranges::count(regions, "build.note.link", &ui::RegionBounds::name);
				REQUIRE(count == (expected.empty() ? 0 : 1));
				if (expected.empty()) return;
				auto box = std::ranges::find(regions, "build.note.link", &ui::RegionBounds::name)->visible;
				REQUIRE(box.height > 0);
				ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
				using Phase = session::Pointer::Phase;
				for (auto phase : {Phase::move, Phase::press, Phase::release})
				{
					CHECK(w.website.empty());
					REQUIRE(controls.deliver(
						surface.input(), session::Pointer{phase, point, ui::PointerButton::primary}, time));
				}
				CHECK(w.website == expected);
				w.website.clear();
			};

			auto detail = std::make_shared<PublicDetail>();
			detail->build.rows.push_back({19, "Tool 3", "Build", "Author", "", 1, 2});
			detail->member = {"overframe:19", "Build",
				"Use **strength** and [Build source](/build/100).\n"
				"[Again](/build/100) [Other](https://example.org/)",
				{}};
			m.show(PlannerTab::discover);
			m.discover.item.set({"Tool 3", "Tool 3", "Melee", 1});
			m.preview.set(detail);
			follow("https://overframe.gg/build/100");
			CHECK(m.preview() == detail);
			CHECK(m.tab() == PlannerTab::discover);

			auto group = std::make_shared<BuildGroup>();
			group->info = {"group", 1, "Saved", "Tool 3", 3, {}};
			group->members.push_back({"one", "First", "[Mod](https://overframe.gg/items/42/?q=a%20b#stats)", {}});
			group->members.push_back({"two", "Second", "Also see <https://overframe.gg/build/22/>.", {}});
			group->members.push_back({"three", "Third",
				"Still visible. [Bad](javascript:alert) [HTTP](http://overframe.gg/)"
				" [Market](https://warframe.market/items/test) [Host](https://overframe.gg.example.org/)"
				" [User](https://overframe.gg@example.org/) [Port](https://overframe.gg:443/)"
				" [Scheme](//example.org/) [Slash](/\\example.org/) [Space](/build/1 2)"
				" [Escape](/build/%xz) [Control](/build/%0a) [Tab](/build/\t1)"
				" [Encoded](/%2fexample.org/) `[Code](/build/2)`"
				" ![Image](/items/1) \\[Escaped](/items/2) [Unclosed](/build/1",
				{}});
			m.show(PlannerTab::groups);
			m.group.set(group);
			m.selected.set("one");
			follow("https://overframe.gg/items/42/?q=a%20b#stats");
			CHECK(m.group() == group);
			CHECK(m.selected() == "one");
			m.selected.set("two");
			follow("https://overframe.gg/build/22/");
			m.selected.set("three");
			follow({});
		}
		SUBCASE("A rejected post is visible above the book and never follows another account")
		{
			w.select(Page::foundry);
			w.prices({"item", "Test Mod", "test_mod"});
			auto owner = std::make_shared<service::MarketAccount>();
			owner->account = "user";
			data.account.value = owner;
			render();
			w.post.submitted.emplace("post", "Test Mod", service::MarketOrder{}, owner);
			data.order = service::EffectReceipt{"post", service::EffectState::rejected};
			render();
			auto regions = surface.accepted()->inspect();
			auto issue = std::ranges::find(regions, "market.post.issue", &ui::RegionBounds::name);
			REQUIRE(issue != regions.end());
			CHECK(issue->visible.height > 0);
			CHECK(w.post.issue().contains("Test Mod"));
			data.account.value = std::make_shared<service::MarketAccount>();
			data.order.reset();
			render();
			CHECK(w.post.issue().empty());
			regions = surface.accepted()->inspect();
			CHECK(std::ranges::find(regions, "market.post.issue", &ui::RegionBounds::name) == regions.end());
		}
		SUBCASE("Account builds opens from the picker and focuses only a mounted private title field")
		{
			auto& m = w.planner;
			m.show(PlannerTab::discover);
			m.discover.filter.set("Tool 2");
			render();
			auto regions = surface.accepted()->inspect();
			auto button = std::ranges::find(regions, "build.account", &ui::RegionBounds::name);
			REQUIRE(button != regions.end());
			auto box = button->visible;
			REQUIRE(box.height > 0);
			ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
			using Phase = session::Pointer::Phase;
			for (auto phase : {Phase::move, Phase::press, Phase::release})
				REQUIRE(controls.deliver(
					surface.input(), session::Pointer{phase, point, ui::PointerButton::primary}, time));
			render();
			REQUIRE(m.all_equipment());
			find();
			CHECK_FALSE(controls.editor());
			m.profile.set({42, "Player"});
			m.title.set("Old");
			auto page = std::make_shared<PublicPage>();
			page->list.total = 1;
			page->list.rows.push_back({7, "Tool 1", "Title", "Creator", "", 4, 1});
			m.results.set(page);
			render();
			replace("Old", "New");
			CHECK(m.title() == "New");
			m.back();
			render();
			CHECK(m.picking_item());
			CHECK(m.discover.filter() == "Tool 2");
		}
		SUBCASE("Ctrl+F selects and replaces the mounted search without opening Market")
		{
			auto& m = w.planner;
			m.show(PlannerTab::equipment);
			m.equipment.filter.set("Tool");
			render();
			m.equipment.list.set(120);
			render();
			replace("Tool", "Tool 1");
			CHECK(m.equipment.filter() == "Tool 1");
			CHECK(m.equipment.list() == 0);
			m.show(PlannerTab::discover);
			m.discover.filter.set("Tool 2");
			render();
			replace("Tool 2", "Tool 3");
			CHECK(m.discover.filter() == "Tool 3");
			CHECK(m.equipment.filter() == "Tool 1");
			m.discover.item.set({"Tool 3", "Tool 3", "Melee", 1});
			m.title.set("Old title");
			auto results = std::make_shared<PublicPage>();
			results->list.total = 20;
			for (unsigned i = 1; i <= results->list.total; ++i)
				results->list.rows.push_back({i, "Tool 3", "Build", "Author", "", 1, 2});
			m.results.set(results);
			render();
			m.discover.content.set(520);
			render();
			REQUIRE(m.discover.content() > 0);
			replace("Old title", "New title");
			CHECK(m.title() == "New title");
			CHECK(m.results() == results);
			CHECK(m.discover.content() == 0);
			m.draft.set(std::make_shared<BuildDraft>());
			render();
			find();
			CHECK_FALSE(controls.editor());
			CHECK(m.draft());
		}
		SUBCASE("Forma controls follow the selected fit and the mounted board uses final slot IDs")
		{
			using Plan = service::FormaPlan;
			auto& m = w.planner;
			auto group = std::make_shared<BuildGroup>();
			group->info = {"g", 7, "Saved", "Tool 3", 2, {}};
			group->baseline = "copy";
			group->capacity = 30;
			group->slots = {{"left", 1, "mod", "vazarin", true, true}, {"right", 0, "mod", "none", true, true}};
			group->members = {{"other", "Other", "", {}}, {"b", "Second", "", {{"Example", "", "left", 1, 10, 1}}}};
			group->members.back().slots = {{"left", 1, "mod", "naramon", true, true}};
			m.group.set(group);
			m.selected.set("b");
			auto region = [&](std::string_view name)
			{
				auto items = surface.accepted()->inspect();
				auto it = std::ranges::find(items, name, &ui::RegionBounds::name);
				return it == items.end() ? ui::Rect{} : it->visible;
			};
			auto press = [&](std::string_view name)
			{
				auto box = region(name);
				REQUIRE(box.height > 0);
				ui::Point point{box.x + box.width / 2, box.y + box.height / 2};
				using Phase = session::Pointer::Phase;
				for (auto phase : {Phase::move, Phase::press, Phase::release})
					REQUIRE(controls.deliver(
						surface.input(), session::Pointer{phase, point, ui::PointerButton::primary}, time));
			};
			std::string labels;
			std::vector<std::string> icons;
			auto inspect = [&]
			{
				render();
				labels.clear();
				icons.clear();
				// Inspect the picture operands on the accepted surface, not the
				// slot projection or the separate textual polarity summary.
				auto visit = [&](auto& self, ui::Layout const& item) -> void
				{
					if (!item) return;
					auto& body = *item->program->body;
					for (unsigned i = 0; i < body.size(); ++i)
					{
						auto op = body[i].op;
						if (auto label = op.label()) labels += label->text + "\n";
						auto picture = op.get<ui::ir::Picture>();
						if (!picture || !picture->image) continue;
						for (auto key : {"naramon", "vazarin", "madurai", "umbra", "universal"})
						{
							auto it = art.icons.find(std::string("polarities/") + key);
							REQUIRE(it != art.icons.end());
							if (*picture->image == it->second) icons.emplace_back(key);
						}
					}
					for (auto& child : item->children) self(self, child);
				};
				visit(visit, surface.accepted());
			};
			inspect();
			CHECK(region("build.calculate").height > 0);
			CHECK(region("build.planned").empty());
			Plan result;
			result.saved.emplace("g", 7);
			result.plan_stamp = 28;
			result.basis = Plan::Basis::snapshot;
			result.status = Plan::Status::optimal;
			result.slots = {{"right", "umbral", "madurai"}, {"left", "madurai", "umbral"}};
			result.operations = {{"left", "right", "umbral"}};
			result.builds = {{"b", 30, 5, {{"left", "right", "madurai", 5}}}};
			m.plan.set(std::make_shared<Plan const>(result));
			inspect();
			CHECK(labels.contains("Saved baseline only"));
			CHECK(labels.contains("Optimal   /   Cost 0"));
			CHECK(labels.contains("0 Forma   /   1 swap"));
			CHECK(labels.contains("Planned capacity: 5 / 30"));
			CHECK_FALSE(labels.contains("No polarity changes needed"));
			CHECK(icons == std::vector<std::string>{"naramon"});
			press("build.planned");
			inspect();
			CHECK(m.page() == MemberPage::planned);
			CHECK(icons == std::vector<std::string>{"umbra", "madurai"});
			CHECK(labels.contains("Empty\n"));
			CHECK(labels.contains("Right\n"));
			CHECK(labels.contains("Planned capacity: 5 / 30"));
			press("build.current");
			inspect();
			CHECK(m.page() == MemberPage::current);
			CHECK(icons == std::vector<std::string>{"naramon"});
			CHECK_FALSE(labels.contains("Right\n"));

			result.operations.clear();
			for (auto& slot : result.slots) slot.before = slot.after;
			m.plan.set(std::make_shared<Plan const>(result));
			inspect();
			CHECK(labels.contains("No polarity changes needed"));
			result.status = Plan::Status::feasible;
			result.cost = 10;
			result.operations = {{"left", "", "umbral"}, {"right", "", "omni"}};
			result.slots = {{"right", "none", "omni"}, {"left", "none", "umbral"}};
			result.builds.front().assignments.front().polarity = "omni";
			m.plan.set(std::make_shared<Plan const>(result));
			inspect();
			CHECK(labels.contains("Feasible   /   Cost 10"));
			CHECK(labels.contains("1 Omni Forma   /   1 Umbral Forma"));
			press("build.planned");
			inspect();
			CHECK(icons == std::vector<std::string>{"umbra", "universal"});
			m.select("other");
			m.display(MemberPage::planned);
			inspect();
			CHECK(m.page() == MemberPage::current);
			CHECK(region("build.planned").empty());
			CHECK(labels.contains("No valid fit"));
			CHECK_FALSE(labels.contains("Planned capacity:"));
			result = {};
			result.status = Plan::Status::impossible;
			result.detail = "Budget too low";
			m.plan.set(std::make_shared<Plan const>(result));
			inspect();
			CHECK(labels.contains("Impossible"));
			CHECK(labels.contains("Budget too low"));
			CHECK(region("build.planned").empty());
			CHECK(region("build.calculate").height > 0);
		}
	}

	TEST_CASE("The shell tint crosses the title gutter and activity badges fit both rail layouts")
	{
		auto art = take(Resources::open());
		compute::Executor pool(3);
		constexpr paint::Extent dims{1160, 860};
		auto check = [&](unsigned zoom, std::optional<std::uint64_t> start, std::string_view trader)
		{
			CAPTURE(zoom);
			Preferences prefs({}, zoom);
			Workbench w(art, prefs, nullptr);
			w.resize(dims, 1, false);
			w.navigate([](Navigation& n) { n.show(Rail::activity); });
			DesktopState data;
			if (start)
			{
				auto page = std::make_shared<service::Calendar>();
				page->items.push_back({"visit", "baro", {}, {}, {}, *start, future_expiry_ms});
				data.calendar.value = page;
			}
			w.publish(data);
			auto tree = w.compose();
			ui::Surface surface(dims);
			compute::Graph graph;
			auto target = take(surface.draw(graph, take(paint::Buffer::allocate(dims)), take(tree.update()),
				{dims.width, dims.height}, art.fonts, {.reduced_motion = true}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto const&, auto const&) noexcept { return true; }));
			auto buffer = std::move(frame).release();
			auto scale = w.screen->scale;
			// A clear strip inside the rail, before the navigation icons.
			auto blue = [&](double y)
			{
				return int(buffer.pixels()[int(y * scale) * buffer.stride() + int(10 * scale)] & 255);
			};
			CHECK(blue(38) == doctest::Approx(blue(43)).epsilon(.04));
			CHECK(blue(43) == doctest::Approx(blue(50)).epsilon(.04));
			CHECK(blue(50) > blue(250));
			CHECK(blue(250) > blue(446));

			auto regions = surface.accepted()->inspect();
			auto badge = [&](std::string_view name)
			{
				auto it = std::ranges::find(regions, name, &ui::RegionBounds::name);
				REQUIRE(it != regions.end());
				CHECK(it->visible.x == doctest::Approx(it->bounds.x));
				CHECK(it->visible.y == doctest::Approx(it->bounds.y));
				CHECK(it->visible.width == doctest::Approx(it->bounds.width));
				CHECK(it->visible.height == doctest::Approx(it->bounds.height));
				return it->bounds;
			};
			auto prime = badge("rail.resurgence");
			auto baro = badge("rail.baro");
			CHECK(prime.width == baro.width);
			CHECK(prime.height == baro.height);
			CHECK(prime.y == baro.y);
			CHECK(prime.right() < baro.x);

			std::vector<std::string_view> icons;
			unsigned captions = 0;
			auto visit = [&](auto& self, ui::Layout const& item) -> void
			{
				if (!item) return;
				auto& body = *item->program->body;
				for (unsigned i = 0; i < body.size(); ++i)
				{
					auto op = body[i].op;
					if (auto label = op.label();
						label && (label->text == "Prime Resurgence" || label->text.starts_with(trader)))
					{
						auto& fit = item->metrics->labels[body.code[i].label];
						REQUIRE(fit.width);
						CHECK(fit.text->width <= *fit.width + .01);
						REQUIRE(fit.text->lines.size() == 1);
						CHECK(fit.text->lines.front().clusters.size() == label->text.size());
						++captions;
					}
					auto picture = op.get<ui::ir::Picture>();
					if (!picture || !picture->image) continue;
					for (auto key : {"activity/aya", "activity/earth", "activity/cetus"})
					{
						auto it = art.icons.find(key);
						REQUIRE(it != art.icons.end());
						if (*picture->image == it->second) icons.emplace_back(key);
					}
				}
				for (auto& child : item->children) self(self, child);
			};
			visit(visit, surface.accepted());
			CHECK(captions == 2);
			CHECK(icons == std::vector<std::string_view>{"activity/aya", "activity/earth", "activity/cetus"});
		};
		check(100, {}, "- - -");
		check(125, future_expiry_ms - 86400000, "Baro in ");
		check(175, 0, "Baro leaves in ");
	}
} // namespace
