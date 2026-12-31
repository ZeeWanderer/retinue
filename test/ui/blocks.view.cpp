#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.layout;

namespace
{
	using namespace retinue::ui;
	using namespace retinue::compute;
	using test::take;

	Layout solve(ViewTree& tree, Layout prior = {}, Proposal proposal = {100, 100})
	{
		Executor pool{2};
		Graph graph;
		auto result = arrange(graph, take(tree.update()), proposal, {}, std::move(prior));
		return take(test::run(pool, std::move(graph), result).second.get());
	}

	struct Tag : View
	{
		int id;
		bool operator==(Tag const&) const = default;
		auto body() const
		{
			return Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10}).wrap(Handler{{unsigned(id)}});
		}
	};

	TEST_CASE("constant ink is shared across bindings while the modifier and conditional ink stay dynamic")
	{
		struct Pair : View
		{
			Observable<bool> selected;
			auto body() const
			{
				static constexpr Color gold{0xffbbaa33};
				bool active = selected();
				HStack()
				{
					Rectangle{}.fill(gold).width(active ? 20 : 10);
					Circle{}.fill(active ? gold : Color{0xff888888}).width(12);
				};
			}
		};
		Observable selected(false);
		auto tree = Pair{.selected = selected}.mount();
		auto a = solve(tree);
		selected.set(true);
		auto b = solve(tree, a);
		auto& first = *a->program->body;
		auto& next = *b->program->body;
		REQUIRE(next.size() == 5);
		REQUIRE(first.code.data() == next.code.data());
		CHECK(&first.paint() == &next.paint());
		auto steps = first.paint().steps;
		REQUIRE(steps.size() == 2);
		CHECK(steps[0].instruction == 2);
		CHECK(steps[1].instruction == 4);
		CHECK(first.values[2] == next.values[2]);
		CHECK(first.values[4] != next.values[4]);
		CHECK(next.motion_sites().empty());
		auto delta = b->program->difference(*a->program);
		CHECK(delta.sites == ((1u << 1) | (1u << 4)));
		CHECK((delta.mask & ir::measure) != 0);
		CHECK((delta.mask & ir::ink) != 0);
		CHECK(b->size.width == a->size.width + 10);
	}

	TEST_CASE("palette constants share the dynamic program but never alias its comparison function")
	{
		using Red = ir::LiteralFill<ir::Fill{{0xffff0000}, 0}>;
		using Green = ir::LiteralFill<ir::Fill{{0xff00ff00}, 0}>;
		ir::Bindings red(Red{});
		ir::Bindings green(Green{});
		ir::Bindings dynamic(ir::leaf(ir::Fill{{0xffff0000}, 0}));
		CHECK(red.code.data() == green.code.data());
		CHECK(red.code.data() == dynamic.code.data());
		CHECK(&red.paint() == &green.paint());
		CHECK(&red.paint() == &dynamic.paint());
		CHECK(red.values[0] != green.values[0]);
		CHECK((red.difference(green).mask & ir::ink) != 0);
		CHECK((green.difference(dynamic).mask & ir::ink) != 0);
		ir::Delta wide;
		wide.add(78, ir::ink);
		CHECK(wide.mask == ir::ink);
		CHECK(wide.sites == ~std::uint64_t{});
	}

	TEST_CASE("paint deltas refer to the accepted predecessor, even across a missed update")
	{
		using retinue::paint::Shape;
		struct Pair : View
		{
			Observable<Color> left, right;
			Observable<double> radius;
			auto body() const
			{
				HStack()
				{
					Rectangle{}.fill(left()).width(12);
					RoundedRectangle{radius()}.fill(right()).width(12);
				};
			}
		};
		Observable left(Color{0xff303030}), right(Color{0xff606060});
		Observable radius(1.);
		auto tree = Pair{.left = left, .right = right, .radius = radius}.mount();
		auto initial = solve(tree);
		REQUIRE(initial->ink->ops().size() == 2);
		REQUIRE(initial->program->body->paint().colors == ((1u << 2) | (1u << 4)));
		left.set({0x80cc9900});
		auto missed = take(tree.update());
		right.set({0xff00aa44});
		auto latest = solve(tree, initial);
		CHECK(latest->program->difference(*missed).sites == (1u << 4));
		CHECK(latest->program->difference(*initial->program).sites == ((1u << 2) | (1u << 4)));
		CHECK(latest->metrics == initial->metrics);
		REQUIRE(latest->ink->ops().size() == 2);
		CHECK(std::get<Shape>(initial->ink->ops()[0]).color.argb == 0xff303030);
		CHECK(std::get<Shape>(latest->ink->ops()[0]).color.argb == 0x80cc9900);
		CHECK(std::get<Shape>(latest->ink->ops()[1]).color.argb == 0xff00aa44);
		auto fresh = solve(tree);
		CHECK(latest->ink->ops()[0] == fresh->ink->ops()[0]);
		CHECK(latest->ink->ops()[1] == fresh->ink->ops()[1]);
		left.set({0});
		auto hidden = solve(tree, latest);
		REQUIRE(hidden->ink->ops().size() == 1);
		right.set({0xffff0000});
		auto changed = solve(tree, hidden);
		CHECK(std::get<Shape>(changed->ink->ops()[0]).color.argb == 0xffff0000);
		left.set({0xffffffff});
		auto restored = solve(tree, changed);
		REQUIRE(restored->ink->ops().size() == 2);
		radius.set(4.);
		auto rounded = solve(tree, restored);
		CHECK(std::get<Shape>(rounded->ink->ops()[1]).radius == 4.);
	}

	TEST_CASE("color slots follow painter order across folded boxes and independent input scopes")
	{
		using retinue::paint::Shape;
		struct Swatch : View
		{
			Observable<Color> fill, edge;
			Observable<double> width, x;
			Observable<unsigned> action;
			auto body() const
			{
				return Rectangle{}
				    .fill(fill())
				    .frame({.width = 10, .height = 6})
				    .padding(2)
				    .background({0xff112233})
				    .border(edge(), {.width = width()})
				    .wrap(Handler{{action()}})
				    .frame({.width = 24, .height = 16})
				    .offset({x(), .25});
			}
		};
		Observable fill(Color{0xff223344}), edge(Color{0xff445566});
		Observable width(1.), x(1.5);
		Observable action(1u);
		auto tree = Swatch{.fill = fill, .edge = edge, .width = width, .x = x, .action = action}.mount();
		auto a = solve(tree);
		auto& plan = a->program->body->paint();
		REQUIRE(plan.steps.size() == 5);
		CHECK(plan.steps[2].instruction == 4); // backdrop
		CHECK(plan.steps[3].instruction == 7); // fill
		CHECK(plan.steps[4].instruction == 3); // border
		CHECK(plan.colors == ((1u << 3) | (1u << 4) | (1u << 7)));
		REQUIRE(a->ink->ops().size() == 3);
		CHECK(std::get<Shape>(a->ink->ops()[0]).rect == (Rect{6.5, 3.25, 14, 10}));
		CHECK(std::get<Shape>(a->ink->ops()[1]).rect == (Rect{8.5, 5.25, 10, 6}));
		CHECK(a->hit({7, 4}) == Action{1});
		fill.set({0xff334455});
		edge.set({0xff557799});
		auto b = solve(tree, a);
		CHECK(b->routes == a->routes);
		CHECK(std::get<Shape>(b->ink->ops()[0]).color.argb == 0xff112233);
		CHECK(std::get<Shape>(b->ink->ops()[1]).color == fill());
		CHECK(std::get<Shape>(b->ink->ops()[2]).color == edge());
		width.set(2);
		edge.set({0xffccbb00});
		auto c = solve(tree, b);
		CHECK(std::get<Shape>(c->ink->ops()[2]).stroke == 2);
		action.set(2);
		auto d = solve(tree, c);
		CHECK(d->ink == c->ink);
		CHECK(d->hit({7, 4}) == Action{2});
		x.set(20);
		fill.set({0xff778899});
		auto moved = solve(tree, d);
		CHECK(moved->metrics == a->metrics);
		CHECK_FALSE(moved->hit({7, 4}));
		CHECK(moved->hit({26, 4}) == Action{2});
		auto fresh = solve(tree);
		REQUIRE(moved->ink->ops().size() == 3);
		REQUIRE(fresh->ink->ops().size() == 3);
		for (unsigned i = 0; i < 3; ++i) CHECK(moved->ink->ops()[i] == fresh->ink->ops()[i]);
	}

	TEST_CASE("identity paint wrappers retain independent routes, translated mounts retain placements")
	{
		struct Ink : View
		{
			auto body() const
			{
				Rectangle{}.fill({0xffffffff}).frame({.width = 20, .height = 10});
			}
		};
		struct Control : View
		{
			Observable<unsigned> command;
			auto body() const
			{
				Ink{}.wrap(Handler{{command()}});
			}
		};
		Observable command(1u);
		auto tree = Control{.command = command}.mount();
		auto a = solve(tree);
		REQUIRE(a->children.size() == 1);
		CHECK(a->ink == a->children[0]->ink);
		CHECK(a->hit({5, 5}) == Action{1});
		command.set(2);
		auto b = solve(tree, a);
		CHECK(b->ink == a->ink);
		CHECK(b->hit({5, 5}) == Action{2});
		struct Moved : View
		{
			auto body() const
			{
				Ink{}.offset({4, 2});
			}
		};
		auto moved = Moved{}.mount();
		auto c = solve(moved);
		CHECK(c->ink != c->children.front()->ink);
		CHECK(c->ink->bounds().x == 4);
		CHECK(c->ink->bounds().y == 2);
		struct Framed : View
		{
			Observable<double> width;
			auto body() const
			{
				return Ink{}.frame({.width = width(), .height = 10});
			}
		};
		Observable width(20.);
		auto framed = Framed{.width = width}.mount();
		auto d = solve(framed);
		CHECK(d->ink == d->children.front()->ink);
		width.set(32);
		auto centered = solve(framed, d);
		CHECK(centered->ink->bounds() == (Rect{6, 0, 20, 10}));
	}

	TEST_CASE("projected groups sample nested box and operand motion in both coordinate spaces")
	{
		using namespace std::chrono_literals;
		struct Panel : View
		{
			Observable<double> x, width, alpha;
			auto body() const
			{
				return Rectangle{}
				    .fill({0xffffffff})
				    .frame({.width = 10, .height = 6})
				    .wrap(Handler{{7}})
				    .frame({.width = width(), .height = 10})
				    .clipped()
				    .opacity(alpha())
				    .offset({x(), 1});
			}
		};
		Observable x(0.), width(10.), alpha(1.);
		auto tree = Panel{.x = x, .width = width, .alpha = alpha}.mount();
		auto initial = solve(tree);
		CHECK(initial->program->body->paint().colors == 0);
		x.set(20);
		width.set(30);
		alpha.set(0);
		auto last = solve(tree, initial);
		CHECK(last->ink->bounds().empty());
		CHECK_FALSE(last->routes);
		auto first = take(sample({}, initial, {Time{}}));
		auto start = take(sample(first, last, {Time{}, Animation{100ms, Curve::linear}}));
		auto middle = take(sample(start, last, {Time{} + 50ms})).visible;
		CHECK(middle->ink->bounds() == (Rect{15, 3, 10, 6}));
		CHECK(middle->hit({16, 4}) == Action{7});
		CHECK_FALSE(middle->hit({2, 4}));
	}

	TEST_CASE("grid columns join intrinsic cells before proposing a remainder to each label")
	{
		struct Table : View
		{
			auto body() const
			{
				Grid({.horizontalSpacing = 4,
					.verticalSpacing = 3,
					.columns = {HorizontalAlignment::leading, HorizontalAlignment::trailing},
					.flexibleColumn = 0})
				{
					ForEach(2u)
					{
						i in
						GridRow()
						{
							Rectangle{}.fill({0xffffffff}).height(10).wrap(Handler{{1}});
							Rectangle{}
								.fill({0xffffffff})
								.frame({.width = i ? 20. : 10., .height = 10})
								.wrap(Handler{{2}});
						};
					};
				};
			}
		};
		auto tree = Table{}.mount();
		auto wide = solve(tree);
		REQUIRE(wide->children.size() == 4);
		CHECK(wide->size == (Size{100, 23}));
		CHECK(wide->children[0]->proposal.width == 76);
		CHECK(wide->children[2]->proposal.width == 76);
		CHECK_FALSE(wide->hit({85, 6}));
		CHECK(wide->hit({95, 6}) == Action{2});
		CHECK(wide->hit({85, 15}) == Action{2});
		auto narrow = solve(tree, wide, {55, 100});
		CHECK(narrow->children[1] == wide->children[1]);
		CHECK(narrow->children[3] == wide->children[3]);
		CHECK(narrow->children[0]->proposal.width == 31);
		CHECK(narrow->hit({30, 8}) == Action{1});
		CHECK_FALSE(narrow->hit({33, 16}));
		CHECK(narrow->hit({36, 16}) == Action{2});
		auto natural = solve(tree, narrow, {});
		CHECK(natural->size == (Size{24, 23}));
	}

	TEST_CASE("fitting alternatives publish only the visible candidate at each proposal")
	{
		struct Adaptive : View
		{
			auto body() const
			{
				ViewThatFits(Axis::horizontal)
				{
					Rectangle{}
						.fill({0xffffffff})
						.frame({.width = 90, .height = 16})
						.wrap(Handler{{1}})
						.inspectionID<"wide">();
					Rectangle{}
						.fill({0xffffffff})
						.frame({.width = 50, .height = 8})
						.wrap(Handler{{2}})
						.inspectionID<"compact">();
					Rectangle{}.fill({0xffffffff}).height(6).wrap(Handler{{3}}).inspectionID<"fallback">();
				};
			}
		};
		auto tree = Adaptive{}.mount();
		auto wide = solve(tree, {}, {90, 8});
		CHECK(wide->size == (Size{90, 16}));
		CHECK(wide->hit({3, 3}) == Action{1});
		auto compact = solve(tree, wide, {70, 60});
		CHECK(compact->size == (Size{50, 8}));
		CHECK(compact->hit({3, 3}) == Action{2});
		CHECK_FALSE(compact->hit({63, 3}));
		CHECK(compact->ink->bounds().width == 50);
		auto visible = compact->inspect();
		REQUIRE(visible.size() == 1);
		CHECK(visible[0].name == "compact");
		auto fallback = solve(tree, compact, {30, 100});
		CHECK(fallback->size == (Size{30, 6}));
		CHECK(fallback->hit({3, 3}) == Action{3});
		CHECK(solve(tree, fallback, {})->hit({3, 3}) == Action{1});
	}

	TEST_CASE("stack priorities negotiate mounted widths before recording ink and hits")
	{
		struct Bar : View
		{
			unsigned id;
			bool operator==(Bar const&) const = default;
			auto body() const
			{
				return Rectangle{}.fill({0xffffffff}).height(10).wrap(Handler{{id}});
			}
		};
		struct Row : View
		{
			auto body() const
			{
				return HStack({.spacing = 3})
				{
					Bar{.id = 1}.flexible({.minimum = 10});
					Bar{.id = 2}.flexible({.maximum = 40, .layoutPriority = 1});
					Tag{.id = 3};
				};
			}
		};
		auto tree = Row{}.mount();
		auto wide = solve(tree);
		REQUIRE(wide->children.size() == 3);
		CHECK(wide->size == (Size{100, 10}));
		CHECK(wide->children[0]->proposal.width == 44);
		CHECK(wide->children[1]->proposal.width == 40);
		CHECK_FALSE(wide->children[2]->proposal.width);
		CHECK(wide->hit({41, 5}) == Action{1});
		auto narrow = solve(tree, wide, {50, 100});
		CHECK(narrow->size == (Size{50, 10}));
		CHECK(narrow->children[0]->size.width == 10);
		CHECK(narrow->children[1]->size.width == 24);
		CHECK(narrow->children[1]->ink->bounds().width == 24);
		CHECK(narrow->children[2] == wide->children[2]);
		CHECK_FALSE(narrow->hit({11, 5}));
		CHECK(narrow->hit({14, 5}) == Action{2});
		CHECK(narrow->hit({41, 5}) == Action{3});
		auto tight = solve(tree, narrow, {20, 100});
		CHECK(tight->size == (Size{26, 10}));
		CHECK(tight->children[1]->size.width == 0);
		CHECK(tight->hit({17, 5}) == Action{3});

		auto fitted = FittingLayout(
			RemainingColumn{.size = {50, 30}}, [](Size) { return Rectangle{}.fill({0xffffffff}); }, Row{})
		                  .mount();
		auto placed = solve(fitted);
		auto plan = (*placed->program->body)[0].op.get<ir::Arrangement>();
		REQUIRE(plan);
		CHECK(placed->children[0]->metrics == plan->measured[0]->metrics);
		CHECK(placed->children[0]->children[1]->proposal.width == 24);
		CHECK(placed->hit({14, 5}) == Action{2});
	}

	TEST_CASE("vertical slots redistribute capped shares and preserve fixed boxes")
	{
		struct Column : View
		{
			auto body() const
			{
				return VStack()
				{
					Rectangle{}.fill({0xffffffff}).width(10).wrap(Handler{{1}}).flexible({.maximum = 20});
					Rectangle{}.fill({0xffffffff}).width(10).wrap(Handler{{2}}).flexible();
					Rectangle{}.fill({0xffffffff}).width(10).wrap(Handler{{3}}).flexible();
					Tag{.id = 4};
				};
			}
		};
		auto tree = Column{}.mount();
		auto layout = solve(tree);
		CHECK(layout->size == (Size{10, 100}));
		CHECK(layout->hit({5, 19}) == Action{1});
		CHECK(layout->hit({5, 20}) == Action{2});
		CHECK(layout->hit({5, 54}) == Action{2});
		CHECK(layout->hit({5, 55}) == Action{3});
		CHECK(layout->hit({5, 90}) == Action{4});
	}

	namespace app
	{
		template <int space>
		auto strip()
		{
			return HStack({.spacing = space});
		}
	} // namespace app

	TEST_CASE("a custom container uses trailing syntax without compiler registration")
	{
		struct Page : View
		{
			bool show;
			auto body() const
			{
				app::strip<3>()
				{
					Tag{.id = 1};
					if (show)
					{
						Tag{.id = 2};
					}
				}
				.padding(1);
			}
		};
		auto tree = Page{.show = true}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 12}));
		CHECK(first->hit({15, 2}) == Action{2});
	}

	TEST_CASE("block syntax branches splice siblings, retain trailing identity and observe only selected input")
	{
		struct Page : View
		{
			Observable<int> mode, hidden;
			auto body() const
			{
				HStack({.spacing = 3})
				{
					if (auto selected = mode(); selected == 1)
					{
						int id = selected;
						Tag local{.id = id};
						local;
						if (hidden())
						{
							Tag{.id = 2};
						}
					}
					else if (selected == 2)
					{
						constexpr auto delta = 1;
						Tag{.id = selected + delta};
					}
					else
					{
						Tag{.id = 4};
					}
					Tag{.id = 5};
				}
				.padding(1);
			}
		};
		Observable mode(0), hidden(0);
		auto tree = Page{.mode = mode, .hidden = hidden}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 12}));
		CHECK(first->hit({2, 2}) == Action{4});
		hidden.set(1);
		CHECK_FALSE(tree.pending());
		mode.set(1);
		auto next = solve(tree, first);
		CHECK(next->size == (Size{38, 12}));
		CHECK(next->hit({15, 2}) == Action{2});
		CHECK(next->hit({28, 2}) == Action{5});
		CHECK(first->children.back() == next->children.back());
		CHECK(first->program->body->code.data() == next->program->body->code.data());
		hidden.set(0);
		CHECK(tree.pending());
		mode.set(2);
		CHECK(solve(tree, next)->hit({2, 2}) == Action{3});
	}

	TEST_CASE("builder helpers emit siblings and scale stays within its layout boundary")
	{
		struct Page : View
		{
			Observable<double> zoom;
			[[retinue::ViewBuilder]]
			auto pair(bool show) const
			{
				Tag{.id = 1};
				if (show)
				{
					Tag{.id = 2}.layoutScale(.5);
				}
			}
			auto body() const
			{
				return HStack({.spacing = 1, .alignment = VerticalAlignment::top})
				{
					HStack({.spacing = 2, .alignment = VerticalAlignment::bottom})
					{
						pair(true);
					}
					.padding(1).layoutScale(zoom());
					Tag{.id = 3};
				};
			}
		};
		Observable zoom(2.);
		auto tree = Page{.zoom = zoom}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{49, 24}));
		CHECK(first->hit({3, 3}) == Action{1});
		CHECK_FALSE(first->hit({27, 7}));
		CHECK(first->hit({27, 13}) == Action{2});
		CHECK(first->hit({40, 1}) == Action{3});
		zoom.set(1.);
		auto next = solve(tree, first);
		CHECK(next->size == (Size{30, 12}));
		CHECK(next->hit({14, 7}) == Action{2});
		CHECK(next->hit({21, 1}) == Action{3});
		zoom.set(0.);
		CHECK_FALSE(tree.update());
	}

	struct Tile
	{
		auto body(auto content) const
		{
			return std::move(content).padding(Edge::horizontal, 1).background({0xff332211});
		}
	};

	TEST_CASE("fractional scaling does not wrap an exact fit but still wraps a subpixel excess")
	{
		struct Row : View
		{
			double limit;
			auto body() const
			{
				return HFlow({.spacing = 1})
				{
					Tag{.id = 1}.width(8.8);
					Tag{.id = 2}.width(8.8);
					Tag{.id = 3}.width(8.8);
					Tag{.id = 4}.width(8.8);
					Tag{.id = 5}.width(8.8);
				}
				.width(limit).layoutScale(1.2);
			}
		};
		auto exact = Row{.limit = 48}.mount();
		auto short_by_fraction = Row{.limit = 47.999}.mount();
		CHECK(solve(exact)->size.height == doctest::Approx(12));
		CHECK(solve(short_by_fraction)->size.height == doctest::Approx(24));
	}

	TEST_CASE("wrapped rows use compiled proposals; translation reuses metrics and moves routes")
	{
		struct Board : View
		{
			Observable<double> x;
			auto body() const
			{
				return HFlow({.spacing = 3, .lineSpacing = 5})
				{
					Tag{.id = 1};
					Tag{.id = 2};
					Tag{.id = 3};
				}
				.width(23).modifier(Tile{}).offset({x(), 0});
			}
		};
		Observable x(0.);
		auto tree = Board{.x = x}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 25}));
		CHECK(first->hit({2, 16}) == Action{3});
		CHECK(first->children[0]->proposal.width == 23);
		CHECK_FALSE(first->children[0]->proposal.height);
		CHECK(first->program->body->constraints.size() == 6);
		x.set(20);
		auto second = solve(tree, first);
		CHECK(second->metrics == first->metrics);
		CHECK_FALSE(second->hit({2, 16}));
		CHECK(second->hit({22, 16}) == Action{3});
		CHECK(second->ink->bounds().x == 20);
	}

	TEST_CASE("scoped defaults do not override explicit styles or leak across views")
	{
		struct Caption : View
		{
			auto body() const
			{
				return HStack()
				{
					Text(R"(a; { HStack() { } })");
					Text("b").font(11).foregroundStyle({0xff778899});
				}
				.padding(8).font(20).foregroundStyle({0xff112233});
			}
		};
		auto tree = Caption{}.mount();
		ir::Snapshot node = take(tree.update());
		while (node->children.size() == 1) node = node->children.front();
		REQUIRE(node->body->size() == 4);
		auto a = (*node->body)[2].op.label();
		auto b = (*node->body)[3].op.label();
		REQUIRE(a);
		REQUIRE(b);
		CHECK(a->style.size == 20);
		CHECK(a->style.color.argb == 0xff112233);
		CHECK(b->style.size == 11);
		CHECK(b->style.color.argb == 0xff778899);
	}

	TEST_CASE("changing explicit identity replaces local state even at a fixed position")
	{
		struct Draft : View
		{
			int initial;
			auto body() const
			{
				return Text(std::to_string(state<"draft">(initial)()));
			}
		};
		struct Page : View
		{
			Observable<int> seed, key;
			auto body() const
			{
				return Draft{.initial = seed()}.id(key());
			}
		};
		Observable seed(1), key(1);
		auto tree = Page{.seed = seed, .key = key}.mount();
		auto first = take(tree.update())->children[0];
		seed.set(2);
		CHECK(take(tree.update())->children[0]->identity == first->identity);
		key.set(2);
		auto next = take(tree.update())->children[0];
		CHECK(next->identity != first->identity);
		CHECK((*next->body)[0].op.label()->text == "2");
	}

	TEST_CASE("two-way property projections ignore unrelated aggregate writes")
	{
		struct Form
		{
			std::string title;
			int rank;
		};
		Observable form(Form{"a", 0});
		auto title = form.binding<&Form::title>();
		auto tree = TextField(title).mount();
		take(tree.update());
		form.update(
			[](auto& f)
			{
				++f.rank;
				return true;
			});
		CHECK_FALSE(tree.pending());
		form.set({"b", 2});
		REQUIRE(tree.pending());
		take(tree.update());
		CHECK(title() == "b");
		std::string saved;
		title.onChange([&](auto& value) { saved = value; }).set("c");
		CHECK(saved == "c");
		CHECK(form->title == "c");
		CHECK(form->rank == 2);
	}

	TEST_CASE("reprojecting a binding retains the same child as passing a stored handle")
	{
		struct Form
		{
			int name, ignored;
		};
		struct Field : View
		{
			Binding<int> name;
			int* calls;
			bool operator==(Field const&) const = default;
			auto body() const
			{
				++*calls;
				return Text(std::to_string(name()));
			}
		};
		struct Parent : View
		{
			Observable<Form> form;
			Binding<int> stored;
			bool reuse;
			int* calls;
			auto body() const
			{
				(void)form->ignored;
				return Field{.name = reuse ? stored : form.binding<&Form::name>(), .calls = calls};
			}
		};
		for (bool reuse : {false, true})
		{
			int calls = 0;
			Observable form(Form{100, 0});
			auto field = form.binding<&Form::name>();
			CHECK(field == form.binding<&Form::name>());
			CHECK(field != form.binding<&Form::ignored>());
			CHECK(field != Observable(Form{100, 0}).binding<&Form::name>());
			auto tree = Parent{.form = form, .stored = field, .reuse = reuse, .calls = &calls}.mount();
			take(tree.update());
			REQUIRE(calls == 1);
			for (int i = 1; i <= 10; ++i)
			{
				form.set({100, i});
				REQUIRE(tree.pending());
				take(tree.update());
			}
			CHECK(calls == 1);
			CHECK(field.set(101));
			take(tree.update());
			CHECK(calls == 2);
			CHECK(form->name == 101);
			CHECK(form->ignored == 10);
		}
	}

	TEST_CASE("a replacement callback on the same projected input reaches the retained action")
	{
		struct Form
		{
			int number;
		};
		struct Edit : View
		{
			Binding<int> number;
			bool operator==(Edit const&) const = default;
			auto body() const
			{
				return Button([value = number] { value.set(42); })
				{
					Rectangle{}.fill({0xffffffff}).frame({.width = 32, .height = 20});
				};
			}
		};
		struct Parent : View
		{
			Observable<Binding<int>> selected;
			auto body() const
			{
				return Edit{.number = selected()};
			}
		};
		Observable form(Form{0});
		auto first = std::make_shared<int>(0), second = std::make_shared<int>(0);
		auto handler = [form](auto output)
		{
			return form.binding().onChange([output](Form const& f) { *output = f.number; });
		};
		auto original = handler(first).binding<&Form::number>();
		auto replacement = handler(second).binding<&Form::number>();
		CHECK(original != replacement);
		Observable selected(original);
		auto tree = Parent{.selected = selected}.mount();
		auto initial = solve(tree);
		auto edit = initial->hit({8, 8});
		REQUIRE(edit);
		REQUIRE(selected.set(replacement));
		CHECK(solve(tree, initial)->hit({8, 8}) == edit);
		REQUIRE(tree.activate(*edit));
		CHECK(*first == 0);
		CHECK(*second == 42);
	}

	TEST_CASE("nested projections subscribe only to their leaf and commit once through the latest owner")
	{
		struct Details
		{
			int number, rank;
			bool operator==(Details const&) const = default;
		};
		struct Form
		{
			Details details;
			int revision;
		};
		struct Label : View
		{
			Binding<Form> form;
			auto body() const
			{
				auto $profile = form;
				Text(std::to_string($profile.details.number()));
			}
		};
		Observable form(Form{{1, 2}, 3});
		constexpr auto path = \.details.number;
		constexpr auto detailsPath = \.details;
		static_assert(path(Form{{1, 2}, 3}) == 1);
		ReadOnly<int> number = form.project(path);
		Binding<int> edit = form.binding(detailsPath.appending(\.number));
		CHECK(form.project(\.self) == form.project());
		CHECK(form.binding(\.self) == form.binding());
		CHECK(edit == form.binding(path));
		CHECK(number == form.project().project(path));
		CHECK(edit == form.binding<&Form::details>().binding<&Details::number>());
		CHECK(number == form.project<&Form::details>().project<&Details::number>());
		CHECK(number == edit.project());

		auto commits = std::make_shared<std::vector<int>>();
		auto owner = form.binding().onChange([commits](Form const& f) { commits->push_back(f.revision); });
		auto details =
			owner.binding<&Form::details>().onChange([commits](Details const& d) { commits->push_back(d.rank); });
		auto field = details.binding(\.number);
		CHECK(field == details.binding<&Details::number>());
		CHECK(field != edit);
		auto observed = field.onChange([commits](int value) { commits->push_back(value); });
		CHECK(observed != field);
		auto tree = Label{.form = owner}.mount();
		take(tree.update());
		form.set({{1, 4}, 5});
		CHECK_FALSE(tree.pending());
		form.update(
			[](Form& f)
			{
				++f.details.rank;
				++f.revision;
				return true;
			});
		CHECK_FALSE(tree.pending());
		CHECK_FALSE(observed.set(1));
		CHECK(commits->empty());
		CHECK(observed.set(7));
		REQUIRE(tree.pending());
		take(tree.update());
		CHECK(number() == 7);
		CHECK(form->details.rank == 5);
		CHECK(form->revision == 6);
		CHECK_FALSE(observed.set(7));
		CHECK_FALSE(tree.pending());
		form.set({{8, 9}, 10});
		CHECK(tree.pending());
		CHECK(observed() == 8);
		CHECK(*commits == (std::vector<int>{6, 5, 7}));
	}

	TEST_CASE("projected handles keep the owner alive without the owner retaining callbacks or itself")
	{
		struct Details
		{
			int number;
		};
		struct Form
		{
			Details details;
			std::shared_ptr<int> lifetime;
		};
		std::weak_ptr<int> lifetime, callback;
		std::optional<ReadOnly<int>> reader;
		std::optional<Binding<int>> writer;
		{
			Observable form(Form{{1}, std::make_shared<int>()});
			lifetime = form->lifetime;
			auto saved = std::make_shared<int>();
			callback = saved;
			writer = form.binding<&Form::details, &Details::number>().onChange([saved](int n) { *saved = n; });
			reader = writer->project();
		}
		REQUIRE_FALSE(lifetime.expired());
		CHECK(writer->set(2));
		CHECK((*reader)() == 2);
		writer.reset();
		CHECK(callback.expired());
		CHECK_FALSE(lifetime.expired());
		reader.reset();
		CHECK(lifetime.expired());
	}

	TEST_CASE("locals between children preserve evaluation order, arity and branch scope")
	{
		struct Row : View
		{
			std::vector<int>* order;
			int mark(int id) const
			{
				order->push_back(id);
				return id;
			}
			auto strip() const
			{
				mark(0);
				return [](Tag a, Tag b, Tag c)
				{
					return HStack()(a, b, c);
				};
			}
			auto body() const
			{
				strip()
				{
					Tag{.id = mark(1)};
					auto middle = mark(2);
					Tag{.id = middle};
					Tag{.id = mark(3)};
				}
				.padding(1);
			}
		};
		std::vector<int> order;
		auto tree = Row{.order = &order}.mount();
		CHECK(solve(tree)->hit({15, 2}) == Action{2});
		CHECK(order == (std::vector<int>{0, 1, 2, 3}));

		struct Panel : View
		{
			bool show;
			[[retinue::ViewBuilder]]
			auto children() const
			{
				Tag{.id = 1};
				auto next = 2;
				if (show)
				{
					Tag{.id = next};
					auto last = next + 1;
					Tag{.id = last};
				}
			}
			auto body() const
			{
				return HStack()
				{
					int offset = 3;
					if (show)
					{
						children();
					}
					else
					{
						Tag{.id = offset + 1};
					}
				};
			}
		};
		auto full = Panel{.show = true}.mount();
		auto shortRow = Panel{.show = false}.mount();
		CHECK(solve(full)->hit({25, 2}) == Action{3});
		CHECK(solve(shortRow)->hit({5, 2}) == Action{4});
	}

	TEST_CASE("implicit results preserve concrete children, indexed row sites and lazy modifiers")
	{
		struct Row : View
		{
			Observable<bool> highlight;
			Observable<int> selected;
			auto body() const
			{
				std::vector<int> entries{1, 3};
				HStack()
				{
					ForEach(entries, byPosition)
					{
						first, i in
						Tag{.id = first};
						auto second = first + 1;
						if (i == 0)
						{
							Tag{.id = second};
						}
					};
					Tag{.id = 4}.when(highlight(), [&](Tag child) { return child.padding(selected()); });
					Tag{.id = 5};
				};
			}
		};
		Observable highlight(false);
		Observable selected(1);
		auto tree = Row{.highlight = highlight, .selected = selected}.mount();
		auto first = solve(tree);
		for (unsigned id = 1; id <= 5; ++id) CHECK(first->hit({id * 10. - 5, 5}) == Action{id});
		selected.set(3);
		CHECK_FALSE(tree.pending());
		highlight.set(true);
		auto next = solve(tree, first);
		CHECK(next->size.width == 56);
		CHECK(first->children.back() == next->children.back());
		CHECK(next->hit({50, 5}) == Action{5});
		selected.set(4);
		CHECK(tree.pending());
	}
} // namespace
