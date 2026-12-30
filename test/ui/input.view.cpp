#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.surface;

namespace
{

	using namespace retinue::ui;
	using namespace retinue::compute;
	using test::take;

	TEST_CASE("a panel remembers a requested zero coordinate across viewport changes")
	{
		PanelPosition position;
		Rect screen{0, 0, 800, 600};
		Size size{300, 400};
		CHECK(position.resolve(screen, size, {200, 80}) == (Point{200, 80}));
		auto commits = std::make_shared<unsigned>();
		auto drag = position.dragGesture([commits](Point) { ++*commits; });
		DragValue move{{200, 80}, {210, 90}, {10, 160}};
		CHECK_FALSE(drag.reached({{}, {4, 6}, {5, 7}}));
		CHECK(drag.reached(move));
		drag.change(move);
		CHECK(position.resolve(screen, size, {200, 80}) == (Point{0, 150}));
		drag.finish({});
		CHECK(position.resolve(screen, size, {200, 80}) == (Point{200, 80}));
		CHECK(*commits == 0);
		drag.change(move);
		drag.finish(move);
		CHECK(*commits == 1);
		CHECK(position.resolve(screen, size, {200, 80}) == (Point{0, 150}));
		CHECK(position.resolve({0, 0, 600, 480}, size, {200, 80}) == (Point{0, 80}));
		CHECK(position.resolve(screen, size, {200, 80}) == (Point{0, 150}));
	}

	TEST_CASE("anchored menus flip and fit the larger usable side in logical points")
	{
		Rect bounds{5, 10, 340, 300};
		PopoverPlacement menu{{310, 48, 24, 22}};
		CHECK(menu.resolve(bounds, {180, 80}) == (Rect{165, 70, 180, 80}));
		menu.anchor.y = 260;
		CHECK(menu.resolve(bounds, {180, 80}) == (Rect{165, 180, 180, 80}));
		menu.anchor.y = 140;
		CHECK(menu.resolve(bounds, {400, 240}) == (Rect{5, 162, 340, 148}));
	}

	struct TestWindow
	{
		Executor pool{2};
		Surface surface{{120, 96}};

		void display(ViewTree& root, bool accept = true)
		{
			Graph graph;
			auto draw = take(
				surface.draw(graph, take(retinue::paint::Buffer::allocate({120, 96})), take(root.update()), {120, 96}));
			auto frame = take(test::run(pool, std::move(graph), draw).second.get());
			REQUIRE(surface.present(frame, [accept](auto&, auto&) noexcept { return accept; }) == accept);
		}
	};

	struct Card : View
	{
		unsigned id;
		Card(unsigned id) : id(id) {}
		bool operator==(Card const&) const = default;
		auto body() const
		{
			return Rectangle{}.fill({0xff123456}).frame({.width = 50, .height = 24}).wrap(Handler{{1, id}});
		}
	};

	TEST_CASE("a mounted tap yields to a drag once, in logical points, even after returning inside")
	{
		struct Counts
		{
			int taps{}, changes{}, ends{};
		};
		struct Tile : View
		{
			Counts* counts;
			Observable<bool> movable;
			auto body() const
			{
				auto drag = DragGesture({.minimumDistance = 5})
				                .onChanged([c = counts](DragValue) { ++c->changes; })
				                .onEnded([c = counts](DragValue) { ++c->ends; });
				return Rectangle{}
				    .fill({0xffffffff})
				    .frame({.width = 48, .height = 32})
				    .onTapGesture([c = counts] { ++c->taps; })
				    .gesture(std::move(drag), {.isEnabled = movable()})
				    .layoutScale(2);
			}
		};
		Counts counts;
		Observable movable(true);
		auto root = Tile{.counts = &counts, .movable = movable}.mount();
		TestWindow window;
		window.display(root);
		auto& input = window.surface.input();
		Point start{8, 8};
		auto press = [&]
		{
			auto hit = input.press(start);
			REQUIRE(hit.control);
			return root.beginDrag(hit.control->target.handler.action, hit.control->origin, start);
		};
		auto drag = press();
		REQUIRE(drag);
		CHECK_FALSE(input.release({36, 8}, PointerButton::secondary));
		input.move({14, 14});
		drag->move({14, 14});
		CHECK(input.pressed());
		auto tap = input.release({14, 14});
		drag->finish(Point{14, 14});
		REQUIRE(tap);
		CHECK(root.activate(*tap));
		CHECK(counts.taps == 1);
		CHECK(counts.changes == 0);
		drag = press();
		REQUIRE(drag);
		input.move({14, 16});
		drag->move({14, 16});
		input.move(start);
		drag->move(start);
		CHECK_FALSE(input.pressed());
		CHECK_FALSE(input.release(start));
		drag->finish(start);
		CHECK(counts.changes == 2);
		CHECK(counts.ends == 1);
		drag = press();
		REQUIRE(drag);
		CHECK_FALSE(input.release({20, 8}));
		drag->finish(Point{20, 8});
		CHECK(counts.ends == 2);
		drag = press();
		REQUIRE(drag);
		input.move({30, 8});
		drag->move({30, 8});
		input.cancel();
		drag->finish({});
		CHECK_FALSE(input.release(start));
		CHECK(counts.ends == 2);
		movable.set(false);
		window.display(root, false);
		CHECK_FALSE(root.activate(*tap));
		CHECK_FALSE(root.beginDrag(*tap, {}, start));
		window.display(root);
		CHECK_FALSE(press());
		auto next = input.release({30, 8});
		REQUIRE(next);
		CHECK(root.activate(*next));
		CHECK(counts.taps == 2);
	}

	TEST_CASE("a round badge lets corner hits through without shrinking keyboard geometry")
	{
		struct Badge : View
		{
			auto body() const
			{
				return Button([] {})
				{
					Circle{}.fill({0xffffffff}).frame({.width = 40, .height = 40});
				}
				.onContextMenu([](Rect) {})
					.contentShape(ContentShape::circle)
					.help("Show reward")
					.frame({.width = 24, .alignment = Alignment::leading})
					.clipped();
			}
		};
		auto root = Badge{}.mount();
		TestWindow window;
		window.display(root);
		auto& input = window.surface.input();
		auto& layout = *input.accepted();
		CHECK_FALSE(layout.pick({1, 1}).control);
		CHECK_FALSE(layout.pick({1, 1}).anchor);
		CHECK_FALSE(layout.contextAt({1, 1}).control);
		CHECK(layout.pick({20, 1}).control);
		CHECK(layout.pick({20, 1}).anchor);
		CHECK(layout.contextAt({20, 1}).control);
		CHECK_FALSE(layout.pick({25, 20}).control);
		auto boxes = layout.input_regions();
		REQUIRE_FALSE(boxes.empty());
		for (auto box : boxes) CHECK_FALSE(box.contains({1, 1}));
		REQUIRE(input.tab());
		CHECK(input.focus()->visible == (Rect{0, 0, 24, 40}));
		CHECK(root.activate(input.focus()->target.handler.action));
	}

	TEST_CASE("anchor changes publish only accepted clipped geometry and never take input")
	{
		using Reports = std::vector<std::optional<Rect>>;
		struct Source : View
		{
			Reports* reports;
			Observable<double> x;
			auto body() const
			{
				return Rectangle{}
				    .fill({0xffffffff})
				    .frame({.width = 32, .height = 18})
				    .onAnchorChange([out = reports](std::optional<Rect> box) { out->push_back(box); })
				    .offset({x(), 0})
				    .clipped()
				    .padding(4)
				    .layoutScale(2);
			}
		};
		Reports reports;
		Observable x(0.);
		auto root = Source{.reports = &reports, .x = x}.mount();
		TestWindow window;
		window.display(root);
		CHECK(reports.empty());
		auto publish = [&]
		{
			window.surface.accepted()->publishScroll(root);
		};
		publish();
		publish();
		REQUIRE(reports.size() == 1);
		CHECK(reports.back() == (Rect{4, 4, 32, 18}));
		CHECK(window.surface.accepted()->input_regions().empty());
		CHECK_FALSE(window.surface.accepted()->pick({10, 10}).anchor);
		x.set(8.);
		window.display(root, false);
		publish();
		CHECK(reports.size() == 1);
		window.display(root);
		publish();
		REQUIRE(reports.size() == 2);
		CHECK(reports.back() == (Rect{12, 4, 24, 18}));
		x.set(40.);
		window.display(root);
		publish();
		publish();
		REQUIRE(reports.size() == 3);
		CHECK_FALSE(reports.back());
	}

	TEST_CASE("measured anchored content flips as it grows and hits at the same scaled location")
	{
		struct Menu : View
		{
			Observable<bool> details{false};
			auto body() const
			{
				return VStack()
				{
					Card(1u);
					if (details())
					{
						Card(2u);
					}
				}
				.anchored({{70, 34, 10, 2}, HorizontalAlignment::leading, 1}, {80, 64}, 2).layoutScale(1.5);
			}
		};
		Menu menu{};
		auto root = Menu(menu).mount();
		TestWindow window;
		window.display(root);
		auto at = [&](Point point)
		{
			auto control = window.surface.input().accepted()->pick(point).control;
			return control ? control->target.handler.action.subject : 0;
		};
		CHECK(at({50, 60}) == 1);
		CHECK(at({50, 30}) == 0);
		CHECK(at({40, 60}) == 0);
		CHECK(at({118, 60}) == 0);
		menu.details.set(true);
		window.display(root);
		CHECK(at({50, 6}) == 1);
		CHECK(at({50, 60}) == 2);
		CHECK(at({50, 78}) == 0);
	}

	TEST_CASE("logical windows place descendants, stack hits and reanchor popovers with their owner")
	{
		struct Inspector : View
		{
			auto body() const
			{
				return ZStack(Alignment::topLeading)
				{
					Card(2u);
					Popover({{30, 0, 20, 24}}, {50, 24})
					{
						Card(3u);
					};
				};
			}
		};
		struct Workspace : View
		{
			PanelPosition owner, other;
			auto body() const
			{
				return WindowGroup({120, 96})
				{
					Window(other, {.minimumSize = {50, 24}, .alignment = Alignment::top})
					{
						Card(1u);
					};
					Window(owner, {.minimumSize = {50, 24}})
					{
						Inspector{};
					};
				};
			}
		};
		Workspace windows{};
		auto root = Workspace(windows).mount();
		TestWindow window;
		auto check = [&](Point point, unsigned id)
		{
			auto control = window.surface.input().accepted()->pick(point).control;
			REQUIRE(control);
			CHECK(control->target.handler.action == (Action{1, id}));
		};
		window.display(root);
		check({40, 5}, 2);
		check({70, 5}, 1);
		check({35, 30}, 3);
		CHECK_FALSE(window.surface.input().accepted()->pick({8, 35}).control);
		windows.owner.set({115, 95});
		window.display(root);
		check({40, 5}, 1);
		check({75, 75}, 2);
		check({75, 55}, 3);
		windows.other.set({30, 40});
		window.display(root);
		check({32, 45}, 1);
		check({75, 55}, 3);
		CHECK_FALSE(window.surface.input().accepted()->pick({40, 5}).control);
	}

	TEST_CASE("a managed stack preserves the exposed target across a raise and keeps holes transparent")
	{
		struct Desktop : View
		{
			Observable<std::vector<unsigned>> order;
			PanelPosition left, right;
			auto body() const
			{
				return WindowGroup({120, 96})
				{
					WindowStack(
						order(),
						[order = order](unsigned id)
						{
							return [order, id]
							{
								order.set({3 - id, id});
							};
						},
						[&](unsigned id)
						{
							return Window(id == 1 ? left : right, {.minimumSize = {50, 24}})
							{
								Card(id);
							};
						});
				};
			}
		};
		Observable order(std::vector{1u, 2u});
		Desktop scene{.order = order};
		scene.right.set({30, 0});
		auto root = std::move(scene).mount();
		TestWindow window;
		window.display(root);
		auto& input = window.surface.input();
		auto hit = input.accepted()->pick({40, 10});
		REQUIRE(hit.control);
		CHECK(hit.control->target.handler.action == (Action{1, 2}));
		CHECK_FALSE(hit.raise.command);
		CHECK_FALSE(input.accepted()->pick({12, 45}).control);
		REQUIRE(input.tab());
		CHECK(input.focus()->target.handler.action == (Action{1, 2}));
		REQUIRE(input.tab());
		CHECK(input.focus()->target.handler.action == (Action{1, 2}));
		auto pressed = input.press({10, 10});
		REQUIRE(pressed.control);
		CHECK(pressed.control->target.handler.action == (Action{1, 1}));
		REQUIRE(root.activate(pressed.raise));
		window.display(root);
		REQUIRE(input.captured().control);
		CHECK(input.captured().control->target == pressed.control->target);
		CHECK(input.release({10, 10}) == (Action{1, 1}));
		CHECK(input.accepted()->pick({40, 10}).control->target.handler.action == (Action{1, 1}));
		auto other = input.press({70, 10});
		REQUIRE(root.activate(other.raise));
		window.display(root);
		CHECK_FALSE(input.release({10, 10}));
		CHECK(input.accepted()->pick({40, 10}).control->target.handler.action == (Action{1, 2}));
	}

	TEST_CASE("a keyed press follows its original target and never transfers to the new occupant")
	{
		struct List : View
		{
			Observable<std::vector<unsigned>> keys;
			List(Observable<std::vector<unsigned>> keys) : keys(keys) {}
			bool operator==(List const&) const = default;
			auto body() const
			{
				return VStack()
				{
					ForEach(keys(), [](unsigned n) { return n; }, [](auto entry) { return Card(entry); });
				};
			}
		};
		TestWindow window;
		auto& input = window.surface.input();
		Observable keys(std::vector{1u, 2u, 3u});
		auto list = List(keys).mount();
		window.display(list);
		input.press({4, 6});
		REQUIRE(input.captured().control);
		auto first = input.captured().control->target;
		CHECK_FALSE(input.keyboard_focus());
		keys.set({3, 2, 1});
		window.display(list);
		REQUIRE(input.captured().control);
		CHECK(input.captured().control->target == first);
		CHECK(input.captured().control->origin.y == 48);
		REQUIRE(input.hover().control);
		CHECK(input.hover().control->target.handler.action.subject == 3);
		CHECK_FALSE(input.release({4, 6}, PointerButton::secondary));
		CHECK(input.captured().control);
		CHECK_FALSE(input.release({4, 6}));
		CHECK_FALSE(input.captured().control);
		input.press({4, 50});
		keys.set({3, 2});
		window.display(list);
		CHECK_FALSE(input.captured().control);
		CHECK_FALSE(input.focus());
		CHECK_FALSE(input.release({4, 6}));
		input.press({4, 6});
		input.leave();
		CHECK(input.captured().control);
		CHECK_FALSE(input.hover().control);
		CHECK(input.release({4, 6}) == (Action{1, 3}));
		input.press({4, 6});
		window.surface.revoke();
		CHECK_FALSE(input.captured().control);
		CHECK_FALSE(input.focus());
		CHECK_FALSE(input.hover().control);
	}

	TEST_CASE("a covered owner redirects just its live controls, including protruding content")
	{
		struct Owner : View
		{
			Observable<bool> presented;
			explicit Owner(Observable<bool> shown) : presented(shown) {}
			bool operator==(Owner const&) const = default;
			auto body() const
			{
				return HStack({.spacing = 12})
				{
					Card(1u);
					Card(2u);
				}
				.frame({.width = 50, .alignment = Alignment::leading})
					.covered(presented(), [shown = presented] { shown.set(false); });
			}
		};
		Observable shown(false);
		auto root = Owner(shown).mount();
		TestWindow window;
		window.display(root);
		auto& in
		= window.surface.input();
		auto regions = in
		.accepted()->input_regions();
		REQUIRE(in.tab());
		in
		.press({70, 12});
		REQUIRE(in.captured().control);
		shown.set(true);
		window.display(root);
		CHECK_FALSE(in.release({70, 12}));
		CHECK_FALSE(in.focus());
		CHECK_FALSE(in.tab());
		CHECK(in.accepted()->input_regions() == regions);
		CHECK_FALSE(in.move({55, 12}).control);
		in
		.press({70, 12});
		auto dismissal = in
		.release({70, 12});
		REQUIRE(dismissal);
		REQUIRE(root.activate(*dismissal));
		CHECK_FALSE(shown());
		window.display(root);
		REQUIRE(in.move({70, 12}).control);
		CHECK(in.hover().control->target.handler.action == (Action{1, 2}));
	}

	TEST_CASE("disabled ancestors retire interaction without exposing controls or the game behind them")
	{
		struct Appearance
		{
			ButtonState* seen;
			auto body(Text, ButtonState state) const
			{
				*seen = state;
				return Rectangle{}.fill({0xffffffff}).frame({.width = 50, .height = 24});
			}
		};
		struct Panel : View
		{
			Observable<bool> blocked;
			Observable<bool> transparent;
			ButtonState* seen;
			int* clicks;
			auto body() const
			{
				return ZStack(Alignment::topLeading)
				{
					Rectangle{}
						.fill({0xff123456})
						.frame({.width = 112, .height = 24})
						.wrap(Handler{{42}, Role::pointer});
					HStack({.spacing = 12})
					{
						Button("Test", [count = clicks] { ++*count; }).buttonStyle(Appearance{seen}).disabled(false);
						Card(2u);
					}
					.disabled(blocked()).allowsHitTesting(!transparent());
				};
			}
		};
		Observable blocked(false), transparent(false);
		ButtonState state{};
		int clicks{};
		auto root = Panel{.blocked = blocked, .transparent = transparent, .seen = &state, .clicks = &clicks}.mount();
		TestWindow window;
		window.display(root);
		auto& in
		= window.surface.input();
		auto regions = in
		.accepted()->input_regions();
		CHECK(state.isEnabled);
		REQUIRE(in.tab());
		auto press = in
		.press({12, 12});
		REQUIRE(press.control);
		auto action = press.control->target.handler.action;
		REQUIRE(root.activate(action));
		blocked.set(true);
		window.display(root);
		CHECK_FALSE(state.isEnabled);
		CHECK_FALSE(in.focus());
		CHECK_FALSE(in.captured().control);
		CHECK_FALSE(in.release({12, 12}));
		CHECK_FALSE(in.tab());
		CHECK_FALSE(root.activate(action));
		CHECK(in.accepted()->input_regions() == regions);
		CHECK(in.accepted()->hit({54, 12}) == Action{42});
		auto inert = in
		.move({12, 12});
		REQUIRE(inert.control);
		CHECK_FALSE(inert.control->target.handler.action.command);
		CHECK_FALSE(inert.control->target.focusable());
		transparent.set(true);
		window.display(root);
		CHECK(in.accepted()->hit({12, 12}) == Action{42});
		transparent.set(false);
		blocked.set(false);
		window.display(root);
		REQUIRE(in.tab());
		CHECK(state.isEnabled);
		CHECK_FALSE(root.activate(action));
		CHECK(root.activate(in.focus()->target.handler.action));
		CHECK(clicks == 2);
	}

	TEST_CASE("keyboard traversal respects enclosing clips and pointer-only controls")
	{
		struct menu : View
		{
			bool operator==(menu const&) const = default;
			auto body() const
			{
				return VStack()
				{
					Card(1u);
					Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 8}).wrap(Handler{{3}, Role::pointer});
					Card(2u);
					Card(3u);
				}
				.frame({.width = 50, .height = 55, .alignment = Alignment::topLeading}).clipped().padding(6);
			}
		};
		TestWindow window;
		auto root = menu().mount();
		window.display(root);
		auto& in
		= window.surface.input();
		REQUIRE(in.tab(true));
		REQUIRE(in.focus());
		CHECK(in.focus()->target.handler.action == (Action{1, 2}));
		CHECK(in.focus()->visible.height == 23);
		CHECK(in.keyboard_focus());
		REQUIRE(in.tab());
		CHECK(in.focus()->target.handler.action.subject == 1);
		REQUIRE(in.tab());
		CHECK(in.focus()->target.handler.action.subject == 2);
		in
		.press({12, 12});
		CHECK_FALSE(in.keyboard_focus());
		CHECK(in.release({12, 12}) == (Action{1, 1}));
		CHECK_FALSE(in.move({12, 63}).control);
	}

	TEST_CASE("a front control shields a viewport; dragging its thumb keeps the scroll owner")
	{
		struct overlay : View
		{
			Observable<double> y;
			Collection<unsigned> items;
			overlay(Observable<double> y, Collection<unsigned> items) : y(y), items(items) {}
			bool operator==(overlay const&) const = default;
			auto body() const
			{
				auto grid = LazyVGrid(
					GridLayout{{120, 96}, {52, 24}, {}, {}}, y, items, [](unsigned id) { return id; },
					[](auto entry) { return Card(entry); });
				return ZStack(Alignment::topLeading)
				{
					grid;
					Card(99u);
				};
			}
		};
		TestWindow window;
		auto& input = window.surface.input();
		Observable y(0.);
		auto items = std::make_shared<std::vector<unsigned>>();
		for (unsigned i = 0; i < 100; ++i) items->push_back(i);
		auto root = overlay(y, Collection<unsigned>(items)).mount();
		window.display(root);
		auto popup = input.move({14, 8});
		REQUIRE(popup.control);
		CHECK(popup.control->target.handler.action == (Action{1, 99}));
		CHECK_FALSE(popup.scroll);
		auto card = input.move({5, 30});
		REQUIRE(card.scroll);
		REQUIRE(card.control);
		CHECK(card.control->target.handler.action.subject == 2);
		input.press({117, 2});
		REQUIRE(input.captured().control);
		CHECK(input.captured().control->target.handler.role == Role::thumb);
		y.set(50.);
		window.display(root);
		auto drag = input.move({-12, 188});
		REQUIRE(drag.scroll);
		CHECK(drag.scroll->offset == 50.);
		CHECK_FALSE(input.release({-12, 188}));
		CHECK_FALSE(input.captured().control);
	}

} // namespace
