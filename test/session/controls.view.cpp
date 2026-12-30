#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.controls;

namespace
{

	using namespace retinue;
	using namespace retinue::session;
	using test::take;

	TEST_CASE("ordered control batches target the accepted editor even with unpublished changes")
	{
		struct Page final : Controller
		{
			ui::TextInput edit;
		} page;
		REQUIRE(page.edit.set("abcdef"));
		auto root = ui::TextField(page.edit).mount();
		ui::Fonts fonts = std::make_shared<std::vector<std::vector<paint::Face>>>(
			std::vector<std::vector<paint::Face>>{{take(paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({160, 32});
		auto target =
			take(surface.draw(graph, take(paint::Buffer::allocate({160, 32})), take(root.update()), {160, 32}, fonts));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		REQUIRE_FALSE(input.accepted()->input_regions().empty());
		struct Transfer final : Clipboard
		{
			bool accept = false;
			std::string copied;
			std::uint64_t ticket{};
			bool offer(std::string_view text, std::uint32_t) override
			{
				if (accept) copied = text;
				return accept;
			}
			bool read(std::uint64_t id) override
			{
				ticket = id;
				return true;
			}
		} transfer;
		Controls controls(page, &transfer);
		controls.attach(&root);
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		REQUIRE(controls.editor());
		REQUIRE(page.edit.select({4, 2}));
		REQUIRE(controls.deliver(input, Compose{.preedit = "test", .destination = page.edit}, {}));
		CHECK(page.edit.composing());
		REQUIRE(controls.deliver(input, Compose{.commit = "X", .before = 1, .after = 1, .destination = page.edit}, {}));
		CHECK(page.edit.text() == "aXf");
		REQUIRE(controls.deliver(input, Compose{.commit = "stale", .destination = ui::TextInput{}}, {}));
		CHECK(page.edit.text() == "aXf");
		REQUIRE(controls.deliver(input, Key{Key::Code::select_all, 0, {}, true, false, true}, {}));
		REQUIRE(controls.deliver(input, Key{Key::Code::other, 0, "Y", true}, {}));
		CHECK(page.edit.text() == "Y");
		auto shortcut = [&](Key::Code key)
		{
			REQUIRE(controls.deliver(input, Key{key, 0, {}, true, false, true}, {}));
		};
		shortcut(Key::Code::select_all);
		shortcut(Key::Code::cut);
		CHECK(page.edit.text() == "Y");
		transfer.accept = true;
		shortcut(Key::Code::cut);
		CHECK(transfer.copied == "Y");
		CHECK(page.edit.text().empty());
		shortcut(Key::Code::paste);
		REQUIRE(page.edit.commit("A"));
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "late"}, {}));
		CHECK(page.edit.text() == "A");
		shortcut(Key::Code::paste);
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "B\r\nextra"}, {}));
		CHECK(page.edit.text() == "AB");
		shortcut(Key::Code::paste);
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "\xFF"}, {}));
		CHECK(page.edit.text() == "AB");
		shortcut(Key::Code::paste);
		REQUIRE(controls.deliver(input, KeyboardFocus{false}, {}));
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "stale"}, {}));
		CHECK(page.edit.text() == "AB");
		REQUIRE(controls.deliver(input, KeyboardFocus{false}, {}));
		CHECK_FALSE(controls.editor());
		CHECK_FALSE(input.focus());
	}

	TEST_CASE("secure bindings accept typing and paste but cannot export a selection")
	{
		Controller page;
		struct Transfer final : Clipboard
		{
			std::uint64_t ticket{};
			bool offered{};
			bool offer(std::string_view, std::uint32_t) override
			{
				offered = true;
				return true;
			}
			bool read(std::uint64_t id) override
			{
				ticket = id;
				return true;
			}
		} transfer;
		ui::Observable<std::string> password{"secret"};
		unsigned submits{};
		auto root = ui::SecureField(password.binding()).onSubmit([count = &submits] { ++*count; }).mount();
		ui::Fonts fonts = std::make_shared<std::vector<std::vector<paint::Face>>>(
			std::vector<std::vector<paint::Face>>{{take(paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});
		compute::Executor pool(1);
		compute::Graph graph;
		ui::Surface surface({160, 32});
		auto target =
			take(surface.draw(graph, take(paint::Buffer::allocate({160, 32})), take(root.update()), {160, 32}, fonts));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		Controls controls(page, &transfer);
		controls.attach(&root);
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		REQUIRE(controls.editor());
		REQUIRE(controls.editor()->secure());
		using enum Key::Code;
		for (auto key : {select_all, copy, cut, paste})
			REQUIRE(controls.deliver(input, Key{key, 0, {}, true, false, true}, {}));
		CHECK_FALSE(transfer.offered);
		CHECK(password() == "secret");
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "new"}, {}));
		REQUIRE(controls.deliver(input, Key{other, 0, "!", true}, {}));
		CHECK(password() == "new!");
		REQUIRE(controls.deliver(input, Key{.code = enter, .pressed = true, .repeat = true}, {}));
		REQUIRE(controls.deliver(input, Key{.code = enter, .pressed = true, .control = true}, {}));
		CHECK(submits == 0);
		REQUIRE(controls.deliver(input, Key{.code = enter, .pressed = true}, {}));
		CHECK(submits == 1);
	}

	TEST_CASE("multiline editing uses the presented rows and preserves newlines through paste and selection")
	{
		struct Page final : Controller
		{
		} page;
		struct Transfer final : Clipboard
		{
			std::uint64_t ticket{};
			bool offer(std::string_view, std::uint32_t) override
			{
				return false;
			}
			bool read(std::uint64_t id) override
			{
				ticket = id;
				return true;
			}
		} transfer;
		ui::Observable<std::string> document{"aaa\nbbb\nccc"};
		unsigned submits{};
		auto root = ui::TextEditor(document.binding()).onSubmit([count = &submits] { ++*count; }).mount();
		ui::Fonts fonts = std::make_shared<std::vector<std::vector<paint::Face>>>(
			std::vector<std::vector<paint::Face>>{{take(paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({180, 100});
		auto target = take(
			surface.draw(graph, take(paint::Buffer::allocate({180, 100})), take(root.update()), {180, 100}, fonts));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		Controls controls(page, &transfer);
		controls.attach(&root);
		auto key = [&](Key::Code code, bool shift = false, bool ctrl = false)
		{
			REQUIRE(controls.deliver(input, Key{code, 0, {}, true, shift, ctrl}, {}));
		};
		key(Key::Code::tab);
		REQUIRE(controls.editor());
		auto edit = *controls.editor();
		REQUIRE(input.focus());
		auto& field = *input.focus()->field;
		REQUIRE(field.text->lines.size() == 3);
		REQUIRE(edit.point(field, {0, field.text->lines[1].top + 1}));
		CHECK(edit.selection().cursor == 4);
		key(Key::Code::up);
		CHECK(edit.selection().cursor == 0);
		key(Key::Code::down, true);
		CHECK(edit.selected() == "aaa\n");
		key(Key::Code::end);
		CHECK(edit.selection().cursor == 7);
		key(Key::Code::enter);
		CHECK(document() == "aaa\nbbb\n\nccc");
		CHECK(submits == 0);
		key(Key::Code::select_all, false, true);
		key(Key::Code::paste, false, true);
		REQUIRE(controls.deliver(input, Paste{transfer.ticket, "line 1\r\nline 2\n"}, {}));
		CHECK(document() == "line 1\nline 2\n");
		CHECK_FALSE(edit.point(field, {1, 1}));
	}

	struct Feedback
	{
		ui::ButtonState* state;
		auto body(auto label, ui::ButtonState value) const
		{
			*state = value;
			return label;
		}
	};

	TEST_CASE("hover deadlines use the event or presentation time, not elapsed machine time")
	{
		using namespace std::chrono_literals;
		struct Help : ui::View
		{
			auto body() const
			{
				return ui::ZStack()
				{
					ui::Button([] {})
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 24});
					}
					.help("Price");
					ui::HelpOverlay(400ms, [](auto const&, ui::Rect) { return ui::Rectangle{}.fill({0xffffffff}); });
				};
			}
		};
		auto tree = Help{}.mount();
		ui::Surface surface({40, 24});
		auto start = ui::Time{} + 5s;
		compute::Executor pool(2);
		compute::Graph graph;
		auto task =
			take(surface.draw(graph, take(paint::Buffer::allocate({40, 24})), take(tree.update(start)), {40, 24}));
		auto frame = take(test::run(pool, std::move(graph), task).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		Controller controller;
		Controls controls(controller);
		controls.attach(&tree);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::move, {8, 4}}, start));
		controls.presented(input, start + 30ms);
		(void)take(tree.update(start + 30ms));
		CHECK(tree.deadline() == start + 400ms);
		input.leave();
		controls.reconcile(input, start + 40ms);
		input.move({8, 4});
		controls.presented(input, start + 50ms);
		(void)take(tree.update(start + 60ms));
		CHECK(tree.deadline() == start + 450ms);
	}

	TEST_CASE("hover follows the accepted subtree and restyles only the captured button")
	{
		struct Parent : ui::View
		{
			int* builds;
			int* edges;
			ui::ButtonState* feedback;
			auto body() const
			{
				++*builds;
				return ui::HStack()
				{
					ui::Button([] {})
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 20, .height = 24});
					}
					.buttonStyle(Feedback{feedback});
					ui::Rectangle{}.fill({0xffffffff}).frame({.width = 20, .height = 24});
				}
				.onHover([counter = edges](bool active) { *counter += active ? 1 : 10; });
			}
		};
		int builds = 0, edges = 0;
		ui::ButtonState style{};
		auto tree = Parent{.builds = &builds, .edges = &edges, .feedback = &style}.mount();
		compute::Executor pool(2);
		ui::Surface surface({40, 24});
		auto draw = [&]
		{
			compute::Graph graph;
			auto task =
				take(surface.draw(graph, take(paint::Buffer::allocate({40, 24})), take(tree.update()), {40, 24}));
			auto frame = take(test::run(pool, std::move(graph), task).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		};
		draw();
		auto& input = surface.input();
		Controller controller;
		Controls controls(controller);
		controls.attach(&tree);
		CHECK_FALSE(input.accepted()->hit({30, 4}));
		CHECK_FALSE(input.nextSection(false));
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		draw();
		CHECK(style.isKeyboardFocused);
		CHECK_FALSE(style.isHovered);
		CHECK(edges == 0);
		auto pointer = [&](Pointer::Phase phase, double x)
		{
			REQUIRE(controls.deliver(input, Pointer{phase, {x, 4}, ui::PointerButton::primary}, {}));
			if (tree.pending()) draw();
			controls.presented(input);
			CHECK_FALSE(tree.pending());
		};
		pointer(Pointer::Phase::move, 5);
		CHECK(style.isHovered);
		CHECK_FALSE(style.isPressed);
		pointer(Pointer::Phase::press, 5);
		CHECK(style.isPressed);
		CHECK_FALSE(style.isKeyboardFocused);
		pointer(Pointer::Phase::move, 30);
		CHECK_FALSE(style.isPressed);
		CHECK_FALSE(style.isHovered);
		pointer(Pointer::Phase::move, 6);
		CHECK(style.isPressed);
		pointer(Pointer::Phase::release, 6);
		CHECK_FALSE(style.isPressed);
		CHECK(edges == 1);
		controls.attach(nullptr);
		CHECK(edges == 11);
		CHECK(builds == 1);
	}

	TEST_CASE("secondary actions are scoped to their container and yield to nested menus")
	{
		struct Tile : ui::View
		{
			int* menu;
			auto body() const
			{
				return ui::Button([] {})
				{
					ui::Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 24});
				}
				.onContextMenu([sink = menu](ui::Rect) { *sink = 1; })
					.padding(8)
					.onContextMenu([sink = menu](ui::Rect r) { *sink = r.width == 56 ? 2 : -1; });
			}
		};
		int menu = 0;
		auto tree = Tile{.menu = &menu}.mount();
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({56, 40});
		auto target = take(surface.draw(graph, take(paint::Buffer::allocate({56, 40})), take(tree.update()), {56, 40}));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		Controller handler;
		Controls controls(handler);
		controls.attach(&tree);
		auto click = [&](ui::Point from, ui::Point to)
		{
			REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, from, ui::PointerButton::secondary}, {}));
			REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, to, ui::PointerButton::secondary}, {}));
		};
		CHECK_FALSE(input.move({4, 4}).control);
		click({4, 4}, {4, 4});
		CHECK(menu == 2);
		click({12, 12}, {12, 12});
		CHECK(menu == 1);
		click({4, 4}, {12, 12});
		click({4, 4}, {70, 4});
		CHECK(menu == 1);
		CHECK_FALSE(input.focus());
	}

	TEST_CASE("mounted actions handle pointer release and keyboard activation without a command adapter")
	{
		struct ButtonView : ui::View
		{
			int* taps;
			int* crossings;
			int* menus;
			ui::Rect* bounds;
			auto body() const
			{
				return ui::Button(
					[count = taps, box = bounds](ui::Rect visible)
					{
						*box = visible;
						++*count;
					})
				{
					ui::Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 24});
				}
				.onContextMenu(
					[count = menus, box = bounds](ui::Rect visible)
					{
						++*count;
						*box = visible;
					})
					.onHover([edges = crossings](bool inside) { *edges += inside ? 1 : 10; });
			}
		};
		int taps = 0, crossings = 0, menus = 0;
		ui::Rect bounds{};
		auto tree = ButtonView{.taps = &taps, .crossings = &crossings, .menus = &menus, .bounds = &bounds}.mount();
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({40, 24});
		auto target = take(surface.draw(graph, take(paint::Buffer::allocate({40, 24})), take(tree.update()), {40, 24}));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		Controller handler;
		Controls controls(handler);
		controls.attach(&tree);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, {4, 4}, ui::PointerButton::primary}, {}));
		CHECK(taps == 0);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, {4, 4}, ui::PointerButton::primary}, {}));
		CHECK(taps == 1);
		CHECK(bounds == (ui::Rect{0, 0, 40, 24}));
		CHECK(crossings == 1);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::move, {50, 0}}, {}));
		CHECK(crossings == 11);
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
		CHECK(taps == 2);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, {4, 4}, ui::PointerButton::secondary}, {}));
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, {4, 4}, ui::PointerButton::secondary}, {}));
		CHECK(menus == 1);
		REQUIRE(controls.deliver(input, Key{Key::Code::context_menu, 0, {}, true}, {}));
		CHECK(menus == 2);
		CHECK(bounds == (ui::Rect{0, 0, 40, 24}));
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, {4, 4}, ui::PointerButton::secondary}, {}));
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, {50, 0}, ui::PointerButton::secondary}, {}));
		CHECK(menus == 2);
		CHECK(taps == 2);
	}

	TEST_CASE("keyboard groups skip disabled content and do not replace ordinary tab order")
	{
		struct Groups : ui::View
		{
			auto body() const
			{
				return ui::HStack()
				{
					ui::HStack()
					{
						ui::Button([] {})
						{
							ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
						};
						ui::Button([] {})
						{
							ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
						};
					}
					.focusSection({.isDefault = true});
					ui::Button([] {})
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
					}
					.allowsHitTesting(false).focusSection();
					ui::Button([] {})
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
					}
					.focusSection();
				};
			}
		};
		auto tree = Groups{}.mount();
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({40, 10});
		auto task = take(surface.draw(graph, take(paint::Buffer::allocate({40, 10})), take(tree.update()), {40, 10}));
		auto frame = take(test::run(pool, std::move(graph), task).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		auto& input = surface.input();
		REQUIRE(input.nextSection(false));
		CHECK(input.focus()->visible.x == 30);
		REQUIRE(input.nextSection(true));
		CHECK(input.focus()->visible.x == 0);
		REQUIRE(input.tab());
		CHECK(input.focus()->visible.x == 10);
		REQUIRE(input.nextSection(false));
		CHECK(input.focus()->visible.x == 30);
	}

	TEST_CASE("binding requests focus without repaint and tracks user focus on the accepted controls")
	{
		enum class Field
		{
			none,
			first,
			second
		};
		struct Form : ui::View
		{
			ui::FocusState<Field> field;
			ui::Rect* bounds;
			auto body() const
			{
				return ui::HStack({.spacing = 4})
				{
					ui::Button([] {})
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
					}
					.focused(field, Field::first);
					ui::Button([box = bounds](ui::Rect r) { *box = r; })
					{
						ui::Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10});
					}
					.focused(field, Field::second);
				}
				.layoutScale(1.5);
			}
		};
		ui::FocusState<Field> field;
		ui::Rect bounds;
		auto tree = Form{.field = field, .bounds = &bounds}.mount();
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({36, 15});
		auto snapshot = take(tree.update());
		auto target = take(surface.draw(graph, take(paint::Buffer::allocate({36, 15})), snapshot, {36, 15}));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		Controller controller;
		Controls controls(controller);
		controls.attach(&tree);
		auto& input = surface.input();
		controls.presented(input);
		field.set(Field::second);
		CHECK(tree.pending());
		CHECK(take(tree.update()) == snapshot);
		controls.presented(input);
		REQUIRE(input.focus());
		CHECK(input.focus()->visible.x == 21);
		REQUIRE(controls.deliver(input, Key{Key::Code::enter, 0, {}, true}, {}));
		CHECK(bounds == (ui::Rect{14, 0, 10, 10}));
		REQUIRE(controls.deliver(input, Key{Key::Code::tab, 0, {}, true}, {}));
		CHECK(field() == Field::first);
		field.set(Field::none);
		CHECK(take(tree.update()) == snapshot);
		controls.presented(input);
		CHECK_FALSE(input.focus());
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::press, {23, 2}}, {}));
		CHECK(field() == Field::second);
		REQUIRE(input.pressed());
		bounds = {};
		REQUIRE(controls.deliver(input, KeyboardFocus{false}, {}));
		CHECK(field() == Field::none);
		CHECK_FALSE(input.captured().control);
		REQUIRE(controls.deliver(input, Pointer{Pointer::Phase::release, {23, 2}}, {}));
		CHECK(bounds == ui::Rect{});
	}

	TEST_CASE("drag uses the original placement across moves and stops at cancellation")
	{
		struct Handle : ui::View
		{
			ui::Observable<ui::Point> location;
			ui::GestureState<bool> dragging;
			ui::Observable<bool> movable;
			int* ended;
			auto body() const
			{
				return ui::Rectangle{}
				    .fill({0xffffffff})
				    .frame({.width = 30, .height = 20})
				    .gesture(ui::DragGesture{}
								 .updating(dragging, [](auto, bool& active) { active = true; })
								 .onChanged([position = location](ui::DragValue drag)
									 { position.set(drag.origin + drag.translation()); })
								 .onEnded([count = ended](auto) { ++*count; }),
						{.isEnabled = movable()})
				    .padding(5);
			}
		};
		ui::Observable<ui::Point> position{{}};
		ui::GestureState<bool> dragging;
		int ended = 0;
		ui::Observable movable(true);
		auto tree = Handle{.location = position, .dragging = dragging, .movable = movable, .ended = &ended}.mount();
		compute::Executor pool(2);
		compute::Graph graph;
		ui::Surface surface({40, 30});
		auto target = take(surface.draw(graph, take(paint::Buffer::allocate({40, 30})), take(tree.update()), {40, 30}));
		auto frame = take(test::run(pool, std::move(graph), target).second.get());
		REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		Controller controller;
		Controls controls(controller);
		controls.attach(&tree);
		auto send = [&](Pointer::Phase phase, ui::Point point = {})
		{
			REQUIRE(controls.deliver(surface.input(), Pointer{phase, point}, {}));
		};
		send(Pointer::Phase::press, {9, 8});
		send(Pointer::Phase::move, {59, 58});
		CHECK(position() == (ui::Point{55, 55}));
		send(Pointer::Phase::move, {10, 10});
		CHECK(position() == (ui::Point{6, 7}));
		REQUIRE(dragging());
		send(Pointer::Phase::cancel);
		CHECK_FALSE(dragging());
		CHECK(ended == 0);
		send(Pointer::Phase::move, {30, 12});
		CHECK(position() == (ui::Point{6, 7}));
		send(Pointer::Phase::press, {9, 8});
		send(Pointer::Phase::move, {12, 10});
		REQUIRE(dragging());
		send(Pointer::Phase::release, {12, 10});
		CHECK_FALSE(dragging());
		CHECK(ended == 1);
		send(Pointer::Phase::press, {9, 8});
		send(Pointer::Phase::move, {18, 10});
		REQUIRE(dragging());
		movable.set(false);
		compute::Graph next;
		auto disabled =
			take(surface.draw(next, take(paint::Buffer::allocate({40, 30})), take(tree.update()), {40, 30}));
		auto pinned = take(test::run(pool, std::move(next), disabled).second.get());
		REQUIRE(surface.present(pinned, [](auto&, auto&) noexcept { return true; }));
		controls.presented(surface.input());
		CHECK_FALSE(dragging());
		CHECK_FALSE(surface.input().captured().control);
		CHECK_FALSE(surface.accepted()->pick({9, 8}).control);
		send(Pointer::Phase::release, {18, 10});
		CHECK(ended == 1);
	}

	TEST_CASE("choice movement skips excluded rows without consuming edit modifiers")
	{
		using enum Key::Code;
		auto enabled = [](unsigned i)
		{
			return i == 1 || i == 3;
		};
		CHECK(choice_index({down, 0, {}, true}, 1, 5, enabled) == 3);
		CHECK(choice_index({down, 0, {}, true}, 3, 5, enabled) == 3);
		CHECK(choice_index({home, 0, {}, true}, 3, 5, enabled) == 1);
		CHECK(choice_index({end, 0, {}, true}, 0, 5, enabled) == 3);
		CHECK(choice_index({up, 0, {}, true}, 1, 5) == 0);
		CHECK_FALSE(choice_index({home, 0, {}, true}, 1, 5, enabled, false));
		CHECK_FALSE(choice_index({up, 0, {}, true, true}, 1, 5));
		CHECK_FALSE(choice_index({down, 0, {}, true}, 0, 0));
		CHECK_FALSE(choice_index({down, 0, {}, true}, 0, 1, enabled));
	}

	TEST_CASE("a focused offscreen control receives the keyboard only after its scroll is accepted")
	{
		struct Menu : ui::View
		{
			ui::Scroll scroll;
			ui::FocusState<unsigned> selected;
			auto body() const
			{
				return ui::ScrollView({{100, 30}, 0}, scroll)
				{
					ui::VStack()
					{
						ui::Button([] {})
						{
							ui::Rectangle{}.fill({0xff808080}).frame({.width = 100, .height = 18});
						}
						.focused(selected, 1u);
						ui::Rectangle{}.fill({0xff808080}).height(31);
						ui::Button([] {})
						{
							ui::Rectangle{}.fill({0xffffffff}).frame({.width = 100, .height = 18});
						}
						.focused(selected, 2u);
					};
				};
			}
		};
		ui::FocusState<unsigned> selected;
		ui::Scroll scroll;
		auto tree = Menu{.scroll = scroll, .selected = selected}.mount();
		compute::Executor pool(2);
		ui::Surface surface({100, 30});
		Controller owner;
		Controls controls(owner);
		controls.attach(&tree);
		auto present = [&]
		{
			compute::Graph graph;
			auto target =
				take(surface.draw(graph, take(paint::Buffer::allocate({100, 30})), take(tree.update()), {100, 30}));
			auto frame = take(test::run(pool, std::move(graph), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
			controls.presented(surface.input());
		};
		selected.set(1);
		present();
		REQUIRE(surface.input().focus());
		CHECK(surface.input().focus()->visible.y == 0);
		selected.set(2);
		present();
		CHECK_FALSE(surface.input().focus());
		CHECK(controls.needs_keyboard(surface.input()));
		CHECK(selected() == 2);
		CHECK(scroll() == 37);
		REQUIRE(tree.pending());
		present();
		REQUIRE(surface.input().focus());
		CHECK(surface.input().focus()->visible == (ui::Rect{0, 12, 100, 18}));
		CHECK(selected() == 2);
	}
} // namespace
