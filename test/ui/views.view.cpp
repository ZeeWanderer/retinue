#include <cstdint>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <variant>
#include <doctest/doctest.h>

import retinue.test;
import retinue.layout;
import retinue.raster;

namespace
{

	using namespace retinue::ui;
	using namespace retinue::compute;
	using test::take;

	struct Harness
	{
		Executor pool{3};
		Fonts fonts = std::make_shared<std::vector<std::vector<retinue::paint::Face>>>(
			std::vector<std::vector<retinue::paint::Face>>{
				{take(retinue::paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});

		Layout solve(ViewTree& root, Layout prior = {}, Proposal proposal = {200, 100})
		{
			Graph g;
			auto layout = arrange(g, take(root.update()), proposal, fonts, std::move(prior));
			return take(test::run(pool, std::move(g), layout).second.get());
		}
	};

	TEST_CASE("baseline alignment follows actual text through padding and fixed-size mounts")
	{
		Harness h;
		Observable<double> guide{5};
		struct Mark : View
		{
			Observable<double> guide;
			auto body() const
			{
				Rectangle{}
					.fill({0xffffffff})
					.frame({.width = 10, .height = 30})
					.alignmentGuide(VerticalAlignment::firstTextBaseline, guide())
					.inspectionID<"mark">();
			}
		};
		struct Row : View
		{
			Observable<double> guide;
			auto body() const
			{
				HStack({.alignment = VerticalAlignment::firstTextBaseline})
				{
					Text("First\nLast").font(22).multiline().inspectionID<"label">().padding(3);
					Mark{.guide = guide};
				};
			}
		};
		auto tree = Row{.guide = guide}.mount();
		auto initial = h.solve(tree);
		auto text = initial->metrics->labels.at(0).text;
		REQUIRE(text->lines.size() == 2);
		auto baseline = text->lines.front().baseline + 3;
		auto first = initial->inspect();
		REQUIRE(first.size() == 2);
		CHECK(first[1].bounds.y + 5 == doctest::Approx(baseline));
		CHECK(initial->metrics->baselines.first == doctest::Approx(baseline));
		CHECK(initial->metrics->baselines.last == doctest::Approx(text->lines.back().baseline + 3));
		guide.set(9);
		auto next = h.solve(tree, initial);
		auto moved = next->inspect();
		REQUIRE(moved.size() == 2);
		CHECK(moved[1].bounds.y + 9 == doctest::Approx(baseline));
		CHECK(next->metrics->labels.at(0).text == text);

		struct LastLine : View
		{
			auto body() const
			{
				HStack({.alignment = VerticalAlignment::lastTextBaseline})
				{
					Text("First\nLast").font(22).multiline().padding(3);
					Text("Value").font(12).inspectionID<"value">();
				};
			}
		};
		auto last = LastLine{}.mount();
		auto row = h.solve(last);
		auto values = row->inspect();
		REQUIRE(values.size() == 1);
		CHECK(values.front().bounds.y + row->metrics->labels.at(1).text->lines.front().baseline ==
			  doctest::Approx(text->lines.back().baseline + 3));
	}

	TEST_CASE("baseline demand follows alignment changes without replacing the mounted view")
	{
		struct Mark : View
		{
			Observable<double> guide;
			bool operator==(Mark const&) const = default;
			auto body() const
			{
				Rectangle{}
					.fill({0xffffffff})
					.frame({.width = 10, .height = 20})
					.alignmentGuide(VerticalAlignment::firstTextBaseline, guide())
					.alignmentGuide(VerticalAlignment::lastTextBaseline, 14)
					.inspectionID<"mark">();
			}
		};
		struct Row : View
		{
			Observable<VerticalAlignment> alignment;
			Observable<double> guide;
			auto body() const
			{
				HStack({.alignment = alignment()})
				{
					Mark{.guide = guide};
					Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 20});
				};
			}
		};
		Harness h;
		Observable alignment(VerticalAlignment::center);
		Observable guide(5.);
		auto tree = Row{.alignment = alignment, .guide = guide}.mount();
		auto plain = h.solve(tree);
		REQUIRE(plain->children.size() == 1);
		CHECK(plain->metrics->baselines == Metrics::Baselines{});
		CHECK(plain->children[0]->metrics->baselines == Metrics::Baselines{});

		alignment.set(VerticalAlignment::firstTextBaseline);
		auto first = h.solve(tree, plain);
		CHECK(first->children[0]->program == plain->children[0]->program);
		CHECK(first->children[0]->ink == plain->children[0]->ink);
		CHECK(first->inspect().at(0).bounds.y == 15);
		alignment.set(VerticalAlignment::lastTextBaseline);
		auto last = h.solve(tree, first);
		CHECK(last->children[0] == first->children[0]);
		CHECK(last->inspect().at(0).bounds.y == 6);

		alignment.set(VerticalAlignment::center);
		auto removed = h.solve(tree, last);
		CHECK(removed->children[0]->program == last->children[0]->program);
		CHECK(removed->children[0]->metrics->baselines == Metrics::Baselines{});
		guide.set(9);
		auto ignored = h.solve(tree, removed);
		CHECK(ignored->metrics == removed->metrics);
		alignment.set(VerticalAlignment::firstTextBaseline);
		CHECK(h.solve(tree, ignored)->inspect().at(0).bounds.y == 11);

		struct Parent : View
		{
			Row row;
			auto body() const
			{
				return row;
			}
		};
		alignment.set(VerticalAlignment::lastTextBaseline);
		auto outer = Parent{.row = Row{.alignment = alignment, .guide = guide}}.mount();
		auto before = h.solve(outer);
		guide.set(3);
		auto after = h.solve(outer, before);
		CHECK(before->children[0]->metrics->baselines.first == 15);
		CHECK(after->children[0]->metrics->baselines.first == 9);
		CHECK(after->metrics == before->metrics);
	}

	TEST_CASE("baseline grids align intrinsic and deferred cells after a new width proposal")
	{
		struct Table : View
		{
			auto body() const
			{
				Grid({.alignment = VerticalAlignment::lastTextBaseline, .flexibleColumn = 0})
				{
					GridRow()
					{
						Rectangle{}
							.fill({0xffffffff})
							.height(20)
							.alignmentGuide(VerticalAlignment::lastTextBaseline, 4)
							.inspectionID<"flex">();
						Rectangle{}
							.fill({0xffffffff})
							.frame({.width = 20, .height = 20})
							.alignmentGuide(VerticalAlignment::lastTextBaseline, 13);
					};
				};
			}
		};
		Harness h;
		auto tree = Table{}.mount();
		auto wide = h.solve(tree);
		CHECK(wide->inspect().at(0).bounds.y == 9);
		auto narrow = h.solve(tree, wide, {80, 100});
		CHECK(narrow->children[1] == wide->children[1]);
		CHECK(narrow->children[0]->size.width == 60);
		CHECK(narrow->inspect().at(0).bounds.y == 9);
		CHECK(narrow->metrics->baselines.last == 13);
	}

	TEST_CASE("a fitting prefix projects requested baselines through its negotiated flexible slot")
	{
		struct Mark : View
		{
			auto body() const
			{
				Rectangle{}.fill({0xffffffff}).height(12).alignmentGuide(VerticalAlignment::firstTextBaseline, 7);
			}
		};
		struct Header : View
		{
			auto body() const
			{
				HStack()
				{
					Mark{}.flexible();
				};
			}
		};
		struct Row : View
		{
			auto body() const
			{
				HStack({.alignment = VerticalAlignment::firstTextBaseline})
				{
					FittingLayout(
						RemainingColumn{.size = {60, 30}}, [](Size) { return Rectangle{}.fill({0xffffffff}); },
						Header{})
						.inspectionID<"fitted">();
					Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 20});
				};
			}
		};
		Harness h;
		auto tree = Row{}.mount();
		auto row = h.solve(tree);
		auto& fitted = row->children.at(0);
		auto plan = (*fitted->program->body)[0].op.get<ir::Arrangement>();
		REQUIRE(plan);
		CHECK(plan->measured[0]->metrics->baselines == Metrics::Baselines{});
		CHECK(fitted->children[0]->children[0]->proposal.width == 60);
		CHECK(fitted->metrics->baselines.first == 7);
		CHECK(row->inspect().at(0).bounds.y == 13);
	}

	TEST_CASE("toggle activation writes a binding but waits for the owner of a saved preference")
	{
		struct Indicator
		{
			bool* shown;

			auto body(Text, bool value, ButtonState) const
			{
				*shown = value;
				return Rectangle{}.fill({0xffffffff}).frame({.width = 80, .height = 32});
			}
		};
		struct Content : View
		{
			Observable<bool> draft;
			Observable<bool> saved;
			bool* local;
			bool* remote;
			int* requests;
			auto body() const
			{
				return VStack({.spacing = 0})
				{
					Toggle("Local", draft.binding()).toggleStyle(Indicator{local});
					Toggle("Saved", saved.project(), [count = requests] { ++*count; }).toggleStyle(Indicator{remote});
				};
			}
		};
		Harness h;
		Observable draft(false);
		Observable saved(false);
		bool local = true, remote = true;
		int requests = 0;
		auto tree =
			Content{.draft = draft, .saved = saved, .local = &local, .remote = &remote, .requests = &requests}.mount();
		auto first = h.solve(tree);
		CHECK_FALSE(local);
		CHECK_FALSE(remote);
		auto top = first->pick({40, 16});
		auto bottom = first->pick({40, 48});
		REQUIRE(top.control);
		REQUIRE(bottom.control);
		CHECK(tree.activate(top.control->target.handler.action));
		CHECK(tree.activate(bottom.control->target.handler.action));
		auto second = h.solve(tree, first);
		CHECK(draft());
		CHECK(local);
		CHECK(requests == 1);
		CHECK_FALSE(saved());
		CHECK_FALSE(remote);
		saved.set(true);
		(void)h.solve(tree, second);
		CHECK(remote);
		CHECK(requests == 1);
	}

	TEST_CASE("help follows the clipped control, wakes once and never intercepts a click")
	{
		using namespace std::chrono_literals;
		struct Content : View
		{
			Rect* seen;
			int* taps;
			auto body() const
			{
				return ZStack(Alignment::topLeading)
				{
					Button([n = taps] { ++*n; })
					{
						Rectangle{}.fill({0xffffffff}).frame({.width = 80, .height = 32});
					}
					.help("Range: 21-25")
						.frame({.width = 80, .height = 18, .alignment = Alignment::topLeading})
						.clipped();
					HelpOverlay(400ms,
						[r = seen](std::string const& text, Rect box)
						{
							if (text == "Range: 21-25") *r = box;
							return Rectangle{}
							    .fill({0xff111111})
							    .frame({.width = 80, .height = 18})
							    .wrap(Handler{{99}});
						});
				}
				.layoutScale(1.5);
			}
		};
		Harness h;
		Rect seen{};
		int taps = 0;
		auto tree = Content{.seen = &seen, .taps = &taps}.mount();
		auto first = h.solve(tree);
		auto pick = first->pick({8, 25});
		REQUIRE(pick.control);
		REQUIRE(pick.anchor);
		CHECK_FALSE(first->pick({8, 28}).anchor);
		auto button = pick.control->target.handler.action;
		auto now = std::chrono::steady_clock::now();
		tree.pointer(button, false, pick.regions, pick.anchor, now);
		(void)take(tree.update(now));
		CHECK(tree.deadline() == now + 400ms);
		tree.pointer(button, false, pick.regions, pick.anchor, now + 200ms);
		(void)take(tree.update(now + 399ms));
		CHECK(seen.empty());
		(void)take(tree.update(now + 400ms));
		CHECK(seen == (Rect{0, 0, 80, 18}));
		CHECK_FALSE(tree.deadline());
		auto visible = h.solve(tree, first);
		CHECK(visible->hit({8, 25}) == button);
		CHECK(tree.activate(button));
		CHECK(taps == 1);
		tree.pointer(button, true, pick.regions, pick.anchor);
		CHECK(tree.pending());
		(void)take(tree.update());
		CHECK_FALSE(tree.deadline());
	}

	TEST_CASE("floating previews clamp after intrinsic height and scale are known")
	{
		struct Panel : View
		{
			Observable<double> progress;
			auto body() const
			{
				return VStack()
				{
					Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 10});
					Rectangle{}.fill({0xffffffff}).frame({.width = 40, .height = 20}).reveal(progress());
				}
				.wrap(Handler{{42}}).position({92, 47}, {100, 50}).layoutScale(2);
			}
		};
		Harness h;
		Observable<double> t(.5);
		auto tree = Panel{.progress = t}.mount();
		auto layout = h.solve(tree);
		CHECK_FALSE(layout->hit({130, 59}));
		CHECK(layout->hit({130, 60}) == Action{42});
		CHECK(layout->hit({199, 99}) == Action{42});
		CHECK_FALSE(layout->hit({119, 91}));
		t.set(1);
		auto full = h.solve(tree, layout);
		CHECK(full->hit({130, 40}) == Action{42});
		CHECK_FALSE(full->hit({130, 39}));
	}

	TEST_CASE("a hover attachment spans its clipped trigger and its separate interactive content")
	{
		struct Content : View
		{
			HoverState<unsigned> hover;
			Observable<bool> enabled;
			int* taps;
			auto body() const
			{
				return ZStack(Alignment::topLeading)
				{
					if (enabled())
					{
						Button([n = taps] { ++*n; })
						{
							Rectangle{}.fill({0xffffffff}).frame({.width = 80, .height = 32});
						}
						.hoverSource(hover, 42u)
							.frame({.width = 80, .height = 18, .alignment = Alignment::topLeading})
							.clipped();
					}
					if (hover())
					{
						Button([n = taps] { *n += 10; })
						{
							Rectangle{}.fill({0xff111111}).frame({.width = 80, .height = 18});
						}
						.hoverContent(*hover()).offset({0, hover()->anchor.bottom()});
					}
				}
				.layoutScale(1.5);
			}
		};
		Harness h;
		int taps = 0;
		HoverState<unsigned> hover;
		Observable<bool> enabled{true};
		auto tree = Content{.hover = hover, .enabled = enabled, .taps = &taps}.mount();
		auto layout = h.solve(tree);
		auto point = [&](double y, bool pressed = false)
		{
			auto pick = layout->pick({8, y});
			tree.pointer(pick.control ? std::optional(pick.control->target.handler.action) : std::nullopt, pressed,
				pick.regions, pick.anchor);
			return pick;
		};
		auto source = point(26);
		REQUIRE(source.control);
		REQUIRE(hover());
		CHECK(hover()->value == 42);
		CHECK(hover()->anchor == (Rect{0, 0, 80, 18}));
		layout = h.solve(tree, layout);
		CHECK(tree.activate(source.control->target.handler.action));
		auto row = point(27, true);
		REQUIRE(row.control);
		REQUIRE(hover());
		CHECK(hover()->anchor == (Rect{0, 0, 80, 18}));
		point(49);
		CHECK(tree.activate(row.control->target.handler.action));
		CHECK(taps == 11);
		point(59);
		CHECK_FALSE(hover());
		layout = h.solve(tree, layout);
		CHECK_FALSE(layout->pick({8, 27}).control);
		point(10);
		layout = h.solve(tree, layout);
		enabled.set(false);
		layout = h.solve(tree, layout);
		CHECK_FALSE(hover());
		CHECK_FALSE(tree.activate(source.control->target.handler.action));
	}

	TEST_CASE("canvas records once, scales once and clips local drawing to its intrinsic bounds")
	{
		Harness h;
		int recordings = 0;
		auto tree = Canvas(
			[count = &recordings](GraphicsContext& context)
			{
				++*count;
				auto text = context.resolve("Short\nLonger caption", {12}, 150, HorizontalAlignment::center);
				REQUIRE(text.glyphs);
				REQUIRE(text.glyphs->lines.size() == 2);
				auto const& row = text.glyphs->lines.front();
				CHECK(row.clusters.front().leading == doctest::Approx((text.glyphs->width - row.width) * .5));
				context.fill({-5, -5, 160, 100}, {0xff123456});
				context.draw(text, {0, 0}, {0xffffffff});
				return Size{80, 40};
			})
		                .layoutScale(1.5)
		                .environment<FontFamilies>(h.fonts)
		                .mount();
		auto first = h.solve(tree);
		auto ink = first->ink->bounds();
		CHECK(ink.width == 120);
		CHECK(ink.height == 60);
		auto second = h.solve(tree, first);
		CHECK(second->ink == first->ink);
		CHECK(recordings == 1);
	}

	TEST_CASE("horizontal trend paths have ink even when their centreline has no height")
	{
		Harness h;
		retinue::paint::Path line;
		line.move(3, 5).line(36, 5);
		auto root = Path{line}.stroke({0xffffffff}, 2).frame({.width = 40, .height = 12}).layoutScale(1.5).mount();
		auto layout = h.solve(root);
		auto box = layout->ink->bounds();
		CHECK(box.width >= 49.5);
		CHECK(box.height >= 3.);
		CHECK(box.contains({25., 7.5}));
	}

	TEST_CASE("only accepted clipped scroll geometry is delivered after a same-size replacement")
	{
		struct Content : View
		{
			Observable<bool> enabled;
			Scroll position;
			auto body() const
			{
				return Group()
				{
					if (enabled())
					{
						ScrollView({{100, 50}, 8}, position)
						{
							Rectangle{}.fill({0xff00ffff}).height(100);
						};
					}
					else
					{
						Rectangle{}.fill({0xff00ffff}).frame({.width = 100, .height = 50}).wrap(Handler{{1}});
					}
				};
			}
		};
		struct Clip : View
		{
			Content child;
			auto body() const
			{
				return child.frame({.width = 100, .height = 35, .alignment = Alignment::topLeading}).clipped();
			}
		};
		Harness h;
		std::vector<ScrollGeometry> events;
		std::vector<std::optional<bool>> previous;
		auto scroll = Scroll{}
		                  .onScrollGeometryChange([&events](ScrollGeometry g) { events.push_back(g); })
		                  .onScrollGeometryChange([](ScrollGeometry const& g) { return g.visibleEnd >= 45; },
							  [&previous](std::optional<bool> old, bool now)
							  {
								  previous.push_back(old);
								  CHECK(now == (previous.size() == 2));
							  });
		Observable enabled(false);
		auto tree = Clip{.child = {.enabled = enabled, .position = scroll}}.mount();
		auto old = h.solve(tree);
		old->publishScroll(tree);
		enabled.set(true);
		auto first = h.solve(tree, old);
		CHECK(events.empty());
		first->publishScroll(tree);
		first->publishScroll(tree);
		REQUIRE(events.size() == 1);
		CHECK(events.front() == (ScrollGeometry{0, 50, 100, 0, 35}));
		scroll.set(12);
		auto next = h.solve(tree, first);
		next->publishScroll(tree);
		REQUIRE(events.size() == 2);
		CHECK(events.back() == (ScrollGeometry{12, 50, 100, 12, 47}));
		scroll.set(13);
		h.solve(tree, next)->publishScroll(tree);
		CHECK(events.size() == 3);
		REQUIRE(previous.size() == 2);
		CHECK_FALSE(previous.front().has_value());
		CHECK(previous.back() == false);
	}

	TEST_CASE("a keyed reveal uses the accepted mixed-height row and propagates through nested viewports")
	{
		Harness h;
		struct Menu : View
		{
			Scroll outer, inner;
			auto body() const
			{
				return ScrollView({{100, 32}, 0}, outer)
				{
					VStack()
					{
						Rectangle{}.fill({0xff101010}).height(44);
						ScrollView({{100, 32}, 0}, inner)
						{
							VStack()
							{
								Rectangle{}.fill({0xff101010}).height(78.5).scrollTarget(0);
								VStack()
								{
									Rectangle{}.fill({0xff101010}).height(10).wrap(Handler{{12}});
									Rectangle{}.fill({0xff101010}).height(5);
								}
								.scrollTarget(8);
								Rectangle{}.fill({0xff101010}).height(9).scrollTarget(9);
							};
						};
					};
				};
			}
		};
		Scroll outer, inner;
		auto tree = Menu{.outer = outer, .inner = inner}.mount();
		auto first = h.solve(tree);
		inner.scrollTo(9);
		REQUIRE(tree.pending());
		auto stale = h.solve(tree, first);
		inner.scrollTo(8);
		CHECK_FALSE(stale->publishScroll(tree));
		CHECK(inner() == 0);
		auto next = h.solve(tree, stale);
		CHECK(next->metrics == first->metrics);
		CHECK(next->publishScroll(tree, Action{12}));
		CHECK(inner() == 61.5);
		CHECK(outer() == 44);
		auto shown = h.solve(tree, next);
		CHECK_FALSE(shown->publishScroll(tree));
		CHECK(shown->hit({50, 18}) == Action{12});
		CHECK(shown->hit({50, 26}) == Action{12});
		CHECK_FALSE(shown->hit({50, 31}));
		inner.scrollTo(0);
		auto interrupted = h.solve(tree, shown);
		inner.pixels(-5, 70.5);
		CHECK_FALSE(interrupted->publishScroll(tree));
		CHECK(inner() == 56.5);
		inner.scrollTo(0);
		CHECK(h.solve(tree, interrupted)->publishScroll(tree));
		CHECK(inner() == 0);
	}

	TEST_CASE("reveal metadata never turns a decoration into a pointer or keyboard target")
	{
		Harness h;
		struct Decoration : View
		{
			auto body() const
			{
				return Rectangle{}.fill({0xff808080}).frame({.width = 80, .height = 20}).scrollTarget(3);
			}
		};
		auto tree = Decoration{}.mount();
		auto frame = h.solve(tree);
		CHECK(frame->input_regions().empty());
		CHECK_FALSE(frame->pick({2, 3}).control);
		CHECK_FALSE(frame->tab({}, false));
		CHECK_FALSE(frame->tab({}, true));
	}

	TEST_CASE("intrinsic scroll uses measured mixed-height content and retains layout on translation")
	{
		Harness h;
		Observable y(0.);
		struct StackView : View
		{
			Observable<double> y;
			auto body() const
			{
				return ScrollView({{100, 50}, 8}, y)
				{
					VStack()
					{
						Rectangle{}.fill({0xff00ffff}).height(37).wrap(Handler{{1}});
						Rectangle{}.fill({0xffff00ff}).height(53).wrap(Handler{{2}});
					};
				};
			}
		};
		auto tree = StackView{.y = y}.mount();
		auto first = h.solve(tree);
		REQUIRE(first->scroll_at({10, 10}));
		CHECK(first->scroll_at({10, 10})->maximum == 40);
		CHECK(first->hit({10, 10}) == (Action{1}));
		y.set(80);
		auto next = h.solve(tree, first);
		CHECK(next->metrics == first->metrics);
		CHECK(next->hit({10, 10}) == (Action{2}));
		CHECK_FALSE(next->scroll_at({10, 51}));
		REQUIRE(next->scroll_at({98, 10}));
		CHECK(next->scroll_at({98, 10})->offset == 40);
	}

	TEST_CASE("a scrolling column reserves the measured fixed insets before routing and painting")
	{
		Harness h;
		struct Page : View
		{
			Observable<double> footer;
			Observable<double> y;
			auto body() const
			{
				return ScrollView({{100, 90}, 6}, y)
				{
					Rectangle{}.fill({0xff111111}).frame({.width = 100, .height = 20}).wrap(Handler{{1}});
					Rectangle{}.fill({0xff222222}).frame({.width = 94, .height = 100}).wrap(Handler{{2}});
					Rectangle{}.fill({0xff333333}).frame({.width = 100, .height = footer()}).wrap(Handler{{3}});
				};
			}
		};
		Observable<double> size{10};
		auto tree = Page{.footer = size, .y = Observable<double>{58}}.mount();
		auto first = h.solve(tree);
		CHECK(first->size == (Size{100, 90}));
		CHECK(first->hit({8, 19}) == (Action{1}));
		REQUIRE(first->scroll_at({8, 20}));
		CHECK(first->scroll_at({8, 20})->maximum == 40);
		CHECK(first->hit({8, 79}) == (Action{2}));
		CHECK(first->hit({8, 80}) == (Action{3}));
		size.set(32);
		auto smaller = h.solve(tree, first);
		REQUIRE(smaller->scroll_at({8, 57}));
		CHECK(smaller->scroll_at({8, 57})->maximum == 62);
		CHECK(smaller->scroll_at({8, 57})->offset == 58);
		CHECK_FALSE(smaller->scroll_at({8, 58}));
		CHECK(smaller->hit({8, 58}) == (Action{3}));
	}

	TEST_CASE("a filled scrolling column keeps its footer fixed as content changes height")
	{
		Harness h;
		struct Page : View
		{
			Observable<bool> fill;
			Observable<double> height;
			Scroll position;
			auto body() const
			{
				return ScrollView({.limit = {100, 90}, .track = 6, .fillHeight = fill()}, position)
				{
					Rectangle{}.fill({0xff111111}).frame({.width = 100, .height = 20});
					Rectangle{}.fill({0xff222222}).frame({.width = 94, .height = height()}).wrap(Handler{{2}});
					Rectangle{}.fill({0xff333333}).frame({.width = 100, .height = 10}).wrap(Handler{{3}});
				};
			}
		};
		Observable<bool> fill{false};
		Observable<double> height{12};
		auto tree = Page{.fill = fill, .height = height, .position = {}}.mount();
		auto first = h.solve(tree);
		CHECK(first->size.height == 42);
		fill.set(true);
		auto filled = h.solve(tree, first);
		CHECK(filled->size.height == 90);
		REQUIRE(filled->scroll_at({8, 74}));
		CHECK(filled->scroll_at({8, 74})->maximum == 0);
		CHECK_FALSE(filled->hit({8, 74}));
		CHECK(filled->hit({8, 80}) == Action{3});
		height.set(102);
		auto full = h.solve(tree, filled);
		REQUIRE(full->scroll_at({8, 74}));
		CHECK(full->scroll_at({8, 74})->maximum == 42);
		CHECK(full->hit({8, 74}) == Action{2});
		CHECK(full->hit({8, 80}) == Action{3});
	}

	TEST_CASE("bounded frames measure intrinsic children and align scaled content within limits")
	{
		Harness h;
		Observable<double> width{12};
		struct Capsule : View
		{
			Observable<double> width;
			auto body() const
			{
				return HStack()
				{
					Rectangle{}
						.fill({0xffffffff})
						.frame({.width = width(), .height = 10})
						.wrap(Handler{{12}})
						.frame({.minWidth = 40, .maxWidth = 70, .minHeight = 16, .alignment = Alignment::trailing})
						.clipped();
				}
				.layoutScale(1.5);
			}
		};
		auto tree = Capsule{.width = width}.mount();
		auto small = h.solve(tree);
		CHECK(small->size == Size{60, 24});
		CHECK_FALSE(small->hit({40, 12}));
		CHECK(small->hit({43, 12}) == Action{12});
		width.set(52);
		auto natural = h.solve(tree, small);
		CHECK(natural->size == Size{78, 24});
		width.set(88);
		auto capped = h.solve(tree, natural);
		CHECK(capped->size == Size{105, 24});
		CHECK(capped->hit({98, 12}) == Action{12});
		CHECK_FALSE(capped->hit({106, 12}));
		struct Caption : View
		{
			auto body() const
			{
				return Text("A very long caption")
				    .font(18)
				    .truncationMode(TruncationMode::tail)
				    .frame({.maxWidth = 80});
			}
		};
		auto label = Caption{}.mount();
		auto fitted = h.solve(label);
		CHECK(fitted->size.width <= 80);
		CHECK(fitted->metrics->labels[0].text->width <= 80);
	}

	TEST_CASE("a minimum text scale responds to proposal changes and preserves its floor")
	{
		Harness h;
		Observable<double> width{190};
		struct Caption : View
		{
			Observable<double> width;
			auto body() const
			{
				return Text("Recommended relics").font(18).minimumScaleFactor(.65).width(width());
			}
		};
		auto tree = Caption{.width = width}.mount();
		auto natural = h.solve(tree);
		width.set(135);
		auto fitted = h.solve(tree, natural);
		CHECK(fitted->size.height < natural->size.height);
		CHECK(fitted->metrics->labels.at(0).text->width <= 136);
		width.set(60);
		auto limited = h.solve(tree, fitted);
		CHECK(limited->metrics->labels.at(0).text->width ==
			  doctest::Approx(natural->metrics->labels.at(0).text->width * .65).epsilon(.01));
		width.set(190);
		CHECK(h.solve(tree, limited)->size == natural->size);
	}

	TEST_CASE("tail truncation keeps graphemes whole and remeasures on width and policy changes")
	{
		Harness h;
		Observable<double> width{200};
		Observable<TruncationMode> mode{TruncationMode::tail};
		struct Label : View
		{
			Observable<double> width;
			Observable<TruncationMode> mode;
			auto body() const
			{
				return Text("e\u0301e\u0301e\u0301e\u0301e\u0301e\u0301e\u0301e\u0301")
				    .font(16)
				    .truncationMode(mode())
				    .width(width());
			}
		};
		auto tree = Label{.width = width, .mode = mode}.mount();
		auto natural = h.solve(tree);
		auto text = [](auto& layout)
		{
			return layout->metrics->labels.at(0).text;
		};
		REQUIRE(text(natural)->lines.front().clusters.size() == 8);
		width.set(180);
		auto roomy = h.solve(tree, natural);
		CHECK(text(roomy) == text(natural));
		width.set(44);
		auto shortLabel = h.solve(tree, roomy);
		REQUIRE(text(shortLabel)->width <= 44);
		auto& clusters = text(shortLabel)->lines.front().clusters;
		REQUIRE(clusters.size() >= 2);
		CHECK(clusters.size() < 8);
		CHECK(clusters.back().begin == 3 * (clusters.size() - 1));
		CHECK(clusters.back().end == clusters.back().begin + 3);
		auto ellipsis = take(retinue::paint::shape("\u2026", {h.fonts->front(), 16}));
		CHECK(text(shortLabel)->runs.back().glyphs.back().id == ellipsis->runs.front().glyphs.front().id);
		width.set(1);
		auto tiny = h.solve(tree, shortLabel);
		CHECK(text(tiny)->width == 0);
		width.set(180);
		auto widened = h.solve(tree, tiny);
		CHECK(text(widened)->width == text(natural)->width);
		width.set(1);
		mode.set(TruncationMode::none);
		auto unlimited = h.solve(tree, widened);
		CHECK(text(unlimited)->width == text(natural)->width);
		mode.set(TruncationMode::tail);
		width.set(200);
		auto restored = h.solve(tree, unlimited);
		CHECK(text(restored)->width == text(natural)->width);
	}

	TEST_CASE("decorations propose the primary size and preserve painter and hit order")
	{
		struct Badge : View
		{
			auto body() const
			{
				return Rectangle{}.fill({0xffeeeeee}).frame({.width = 11, .height = 7}).wrap(Handler{{13}});
			}
		};
		struct Card : View
		{
			Observable<double> width;
			auto body() const
			{
				return Rectangle{}
				    .fill({0xff009933})
				    .frame({.width = width(), .height = 30})
				    .wrap(Handler{{12}})
				    .background()
				{
					Rectangle{}.fill({0xffee0000}).wrap(Handler{{11}});
				}
				.overlay(Alignment::bottomTrailing)
				{
					Badge{};
				};
			}
		};
		Harness h;
		Observable width{52.};
		auto tree = Card{.width = width}.mount();
		auto first = h.solve(tree);
		CHECK(first->size == (Size{52, 30}));
		CHECK(first->hit({12, 26}) == (Action{12}));
		CHECK(first->hit({51, 29}) == (Action{13}));
		width.set(95);
		auto wider = h.solve(tree, first);
		CHECK(wider->size == (Size{95, 30}));
		CHECK(wider->hit({51, 29}) == (Action{12}));
		CHECK(wider->hit({94, 29}) == (Action{13}));
		CHECK_FALSE(wider->hit({99, 29}));
	}

	TEST_CASE("an inner shadow changes ink without changing the measured slot or hit region")
	{
		struct Slot : View
		{
			Observable<Color> glow;
			auto body() const
			{
				return Circle{}
				    .fill({0xff172839})
				    .frame({.width = 40, .height = 40})
				    .wrap(Handler{{71}})
				    .innerShadow(glow(), {.blur = 4, .spread = 1, .cornerRadius = 20});
			}
		};
		Harness h;
		Observable<Color> glow{{0}};
		auto tree = Slot{.glow = glow}.mount();
		auto initial = h.solve(tree);
		glow.set({0xff46d234});
		auto ready = h.solve(tree, initial);
		CHECK(ready->size == (Size{40, 40}));
		CHECK(initial->metrics == ready->metrics);
		CHECK(ready->hit({3, 20}) == (Action{71}));
		CHECK(initial->ink != ready->ink);
		CHECK(initial->ink->bounds() == ready->ink->bounds());
	}

	TEST_CASE("patching backdrop and text preserves the old list and refreshes renderer evidence")
	{
		struct Caption : View
		{
			Observable<Color> background, tint;
			auto body() const
			{
				Text("Status").foregroundStyle(tint()).padding(12).background(background());
			}
		};
		Harness h;
		Observable background(Color{0xff203040}), tint(Color{0xffeeeeee});
		auto tree = Caption{.background = background, .tint = tint}.mount();
		auto first = h.solve(tree);
		REQUIRE(first->ink->facts().opaque_base);
		REQUIRE(first->ink->ops().size() == 2);
		background.set({0x80203040});
		tint.set({0xffff8800});
		auto second = h.solve(tree, first);
		CHECK(first->ink->facts().opaque_base);
		CHECK_FALSE(second->ink->facts().opaque_base);
		CHECK(second->metrics == first->metrics);
		CHECK(second->ink->facts().local.glyphs == first->ink->facts().local.glyphs);
		REQUIRE(second->ink->ops().size() == 2);
		auto& old = std::get<retinue::paint::Label>(first->ink->ops()[1]);
		auto& current = std::get<retinue::paint::Label>(second->ink->ops()[1]);
		CHECK(old.content == current.content);
		CHECK(old.color.argb == 0xffeeeeee);
		CHECK(current.color.argb == 0xffff8800);
		tint.set({0});
		auto empty = h.solve(tree, second);
		CHECK(empty->ink->ops().size() == 1);
		background.set({0xff203040});
		tint.set({0xffeeeeee});
		auto restored = h.solve(tree, empty);
		CHECK(restored->ink->facts().opaque_base);
		CHECK(restored->ink->ops().size() == 2);
	}

	TEST_CASE("a composite mask consumes the primary size and affects ink once, never input")
	{
		struct Stencil : View
		{
			Observable<Color> tint;
			auto body() const
			{
				return ZStack()
				{
					Rectangle{}.fill(tint()).wrap(Handler{{99}});
				};
			}
		};
		struct Tag : View
		{
			Observable<Color> tint;
			auto body() const
			{
				return ZStack()
				{
					Rectangle{}.fill({0xff00ff00});
					Rectangle{}.fill({0xffff0000});
				}
				.frame({.width = 32, .height = 18}).wrap(Handler{{71}}).mask()
				{
					Stencil{.tint = tint};
				}
				.padding(3).background({0xff0000ff});
			}
		};
		Harness h;
		Observable<Color> tint{{0x80000000}};
		auto tree = Tag{.tint = tint}.mount();
		auto layout = h.solve(tree);
		auto pixel = [&](Layout const& view)
		{
			retinue::paint::Extent size{200, 100};
			retinue::paint::Output window(size);
			Graph graph;
			auto pass = take(window.prepare(take(retinue::paint::Buffer::allocate(size)), {}));
			auto product = std::move(pass).encode(graph, view->ink);
			auto frame = take(test::run(h.pool, std::move(graph), product).second.get());
			CHECK(frame.buffer().pixels()[0] == 0xff0000ff);
			return frame.buffer().pixels()[8 * 200 + 10];
		};
		CHECK(layout->size == (Size{38, 24}));
		CHECK(layout->hit({5, 5}) == (Action{71}));
		CHECK(pixel(layout) == 0xff80007f);
		tint.set({0xffffffff});
		auto opaque = h.solve(tree, layout);
		CHECK(opaque->metrics == layout->metrics);
		CHECK(pixel(opaque) == 0xffff0000);
		tint.set({0});
		CHECK(pixel(h.solve(tree, opaque)) == 0xff0000ff);
	}

	struct Counters
	{
		int parent{}, left{}, right{};
	};

	TEST_CASE("the image proposal selects a shared rendition without putting demand in the worker layout")
	{
		struct Provider final : ImageProvider
		{
			mutable std::vector<unsigned> calls;
			mutable std::weak_ptr<Observable<Pixels> const> pending;
			Lease resolve(unsigned edge) const override
			{
				calls.push_back(edge);
				auto slot = std::make_shared<Observable<Pixels>>(nullptr);
				pending = slot;
				return slot;
			}
		};
		struct Tile : View
		{
			Observable<ImageResource> resource;
			Observable<Interpolation> filter;
			auto body() const
			{
				return Image(resource()).resizable().interpolation(filter()).frame({.width = 40, .height = 32});
			}
		};
		Harness h;
		auto first = std::make_shared<Provider>(), next = std::make_shared<Provider>();
		Observable<ImageResource> source(first);
		Observable<Interpolation> filter(Interpolation::linear);
		auto root = Tile{.resource = source, .filter = filter}.layoutScale(1.2).mount();
		auto a = h.solve(root);
		CHECK(a->ink->bounds().empty());
		CHECK(first->calls == std::vector<unsigned>{48});
		REQUIRE_FALSE(first->pending.expired());
		source.set(next);
		auto b = h.solve(root, a);
		CHECK(first->pending.expired());
		REQUIRE_FALSE(next->pending.expired());
		auto image = std::make_shared<retinue::paint::Image>(
			take(retinue::paint::Image::open(TEST_ART "/warframe/platinum.png")));
		next->pending.lock()->set(image);
		auto c = h.solve(root, b);
		CHECK_FALSE(c->ink->bounds().empty());
		CHECK(next->calls.size() == 1);
		root.displayScale(1.5);
		auto d = h.solve(root, c);
		CHECK(d->ink->bounds() == c->ink->bounds());
		REQUIRE(next->calls.size() == 2);
		CHECK(next->calls.back() == 72);
		filter.set(Interpolation::none);
		auto raw = h.solve(root, d);
		CHECK(next->calls.back() == 0);
		CHECK(raw->ink->bounds().empty());
		next->pending.lock()->set(image);
		auto ready = h.solve(root, raw);
		CHECK_FALSE(ready->ink->bounds().empty());
		source.set(nullptr);
		auto cleared = h.solve(root, ready);
		CHECK(next->pending.expired());
		CHECK(cleared->ink->bounds().empty());
	}

	TEST_CASE("packaged image layout uses the same sizing modifiers for vectors and pixels")
	{
		struct Tile : View
		{
			retinue::paint::Asset artwork;
			auto body() const
			{
				return Image(artwork).scaledToFit().frame({.width = 60, .height = 30});
			}
		};
		Harness h;
		auto icon = take(retinue::paint::Asset::open(TEST_ART "/wfgui/ui/nav_builds.svg"));
		auto vector = Tile{.artwork = icon}.mount();
		auto bitmap = Tile{.artwork = take(icon.rasterize(96))}.mount();
		auto result = h.solve(vector);
		CHECK(result->ink->bounds() == (Rect{15, 0, 30, 30}));
		CHECK(result->ink->bounds() == h.solve(bitmap)->ink->bounds());
		auto natural = Image(icon).frame({.width = 60, .height = 60}).layoutScale(1).mount();
		CHECK(h.solve(natural)->ink->bounds() == (Rect{6, 6, 48, 48}));
	}

	TEST_CASE("late and replacement images in a fixed slot change only contained ink")
	{
		Harness h;
		using Pixels = std::shared_ptr<retinue::paint::Image const>;
		Observable<Pixels> source{nullptr};
		struct Tile : View
		{
			Observable<Pixels> pixels;
			Tile(Observable<Pixels> pixels) : pixels(pixels) {}
			bool operator==(Tile const&) const = default;
			auto body() const
			{
				return Image(pixels()).scaledToFit().frame({.width = 48, .height = 24}).wrap(Handler{{21}});
			}
		};
		auto root = Tile(source).mount();
		auto empty = h.solve(root);
		CHECK(empty->ink->bounds().empty());
		CHECK(empty->size == (Size{48, 24}));
		auto original = take(retinue::paint::Image::open(TEST_ART "/warframe/platinum.png"));
		source.set(std::make_shared<retinue::paint::Image>(take(original.resample(20, 20))));
		auto square = h.solve(root, empty);
		CHECK(square->metrics == empty->metrics);
		CHECK(square->routes == empty->routes);
		CHECK(square->ink->bounds() == (Rect{12, 0, 24, 24}));
		source.set(std::make_shared<retinue::paint::Image>(take(original.resample(80, 20))));
		auto wide = h.solve(root, square);
		CHECK(wide->metrics == square->metrics);
		CHECK(wide->ink->bounds() == (Rect{0, 6, 48, 12}));
		struct Masked : View
		{
			Pixels pixels;
			auto body() const
			{
				return Image(pixels).scaledToFit().frame({.width = 48, .height = 48}).clipShape(Circle{});
			}
		};
		auto masked = Masked{.pixels = source()}.mount();
		auto masked_layout = h.solve(masked);
		REQUIRE(masked_layout->children.size() == 1);
		auto ops = masked_layout->children[0]->ink->ops();
		REQUIRE(ops.size() == 1);
		auto group = std::get_if<retinue::paint::Placement>(&ops.front());
		REQUIRE(group);
		auto mask = group->child()->mask();
		REQUIRE(mask);
		REQUIRE(mask->circle);
		CHECK(mask->circle->rect == (Rect{0, 18, 48, 12}));
		CHECK(mask->circle->radius == 24);
		source.set(nullptr);
		auto removed = h.solve(root, wide);
		CHECK(removed->metrics == empty->metrics);
		CHECK(removed->ink->bounds().empty());
		CHECK(removed->hit({1, 1}) == (Action{21}));
	}

	struct Field : View
	{
		Observable<std::string> label;
		int* calls;
		std::uint64_t id;
		Field(Observable<std::string> label, int* calls, std::uint64_t id) : label(label), calls(calls), id(id) {}
		bool operator==(Field const&) const = default;
		auto body() const
		{
			++*calls;
			return Text(label())
			    .frame({.width = 72, .height = 24})
			    .background({0xff304060}, {.cornerRadius = 4})
			    .wrap(Handler{{1, id}});
		}
	};

	struct Bar : View
	{
		Observable<std::string> left;
		Observable<std::string> right;
		Counters* calls;
		Bar(Observable<std::string> left, Observable<std::string> right, Counters* calls)
			: left(left), right(right), calls(calls)
		{
		}
		bool operator==(Bar const&) const = default;
		auto body() const
		{
			++calls->parent;
			return HStack({.spacing = 4})
			{
				Field(left, &calls->left, 1);
				Spacer();
				Field(right, &calls->right, 2);
			}
			.padding(4).background({0xff102030});
		}
	};

	TEST_CASE("view transactions scope withAnimation across independently invalidated readers")
	{
		using namespace std::chrono_literals;
		struct Dot : View
		{
			Observable<double> x;
			auto body() const
			{
				return Rectangle{}
				    .fill({0xffffffff})
				    .frame({.width = 8, .height = 10})
				    .wrap(Handler{{1}})
				    .offset({x(), 0})
				    .frame({.width = 100, .height = 10, .alignment = Alignment::topLeading});
			}
		};
		struct Rows : View
		{
			Observable<double> x;
			int* builds;
			auto body() const
			{
				++*builds;
				return VStack({.spacing = 0})
				{
					Dot{.x = x}.transaction([](ViewTransaction& tx) { tx.animation.reset(); });
					Dot{.x = x}
						.transaction(
							[](auto& tx)
							{
								if (tx.animation) tx.animation->duration *= 2;
							})
						.transaction(
							[](auto& tx)
							{
								if (tx.animation) tx.animation->duration += 50ms;
							});
					Dot{.x = x};
				};
			}
		};
		Harness h;
		Observable x(0.);
		int builds{};
		auto tree = Rows{.x = x, .builds = &builds}.mount();
		auto first = take(sample({}, h.solve(tree), {Time{}, {}}));
		withAnimation({100ms, Curve::linear}, [&] { x.set(60.); });
		auto start = take(sample(first, h.solve(tree, first.destination), {Time{}, {}}));
		REQUIRE(start.interval);
		CHECK(start.interval->duration == 300ms);
		auto mid = take(sample(start, start.destination, {Time{} + 50ms, {}}));
		CHECK(mid.visible->hit({61, 5}));
		CHECK(mid.visible->hit({11, 15}));
		CHECK(mid.visible->hit({31, 25}));
		CHECK(builds == 1);
		CHECK_FALSE(tree.pending());
		auto end = take(sample(mid, mid.destination, {Time{} + 300ms, {}}));
		x.set(0.);
		auto reset = take(sample(end, h.solve(tree, end.destination), {Time{} + 310ms, {}}));
		CHECK_FALSE(reset.interval);
		CHECK(reset.visible->hit({1, 15}));
	}

	TEST_CASE("view transactions shorten the presentation deadline without keeping an idle parent alive")
	{
		using namespace std::chrono_literals;
		struct Fade : View
		{
			Observable<double> alpha;
			auto body() const
			{
				return Rectangle{}
				    .fill({0xffffffff})
				    .opacity(alpha())
				    .transaction(
						[](auto& tx)
						{
							if (tx.animation) tx.animation->duration /= 4;
						})
				    .animation({400ms, Curve::linear}, alpha());
			}
		};
		Harness h;
		Observable alpha(0.);
		auto tree = Fade{.alpha = alpha}.mount();
		auto first = take(sample({}, h.solve(tree), {Time{}, {}}));
		alpha.set(1.);
		auto next = take(sample(first, h.solve(tree, first.destination), {Time{}, {}}));
		REQUIRE(next.interval);
		CHECK(next.interval->duration == 100ms);
		CHECK_FALSE(take(sample(next, next.destination, {Time{} + 100ms, {}})).interval);
	}

	TEST_CASE("view transactions resolve before animatable inputs and can disable inner value animations")
	{
		using namespace std::chrono_literals;
		struct Bar : View
		{
			double width;
			double* seen;
			auto animatableData()
			{
				return std::tie(width);
			}
			auto body() const
			{
				*seen = width;
				return Rectangle{}.fill({0xffffffff}).frame({.width = width, .height = 10});
			}
		};
		struct Bars : View
		{
			Observable<double> width;
			double *snap, *slow;
			auto body() const
			{
				return VStack()
				{
					Bar{.width = width(), .seen = snap}
						.animation({100ms, Curve::linear}, width())
						.transaction(
							[](auto& tx)
							{
								tx.animation.reset();
								tx.disablesAnimations = true;
							});
					Bar{.width = width(), .seen = slow}.transaction(
						[](auto& tx) { tx.animation = Animation{200ms, Curve::linear}; });
				}
				.animation({100ms, Curve::linear}, width());
			}
		};
		Observable width(20.);
		double snap{}, slow{};
		auto tree = Bars{.width = width, .snap = &snap, .slow = &slow}.mount();
		(void)take(tree.update(Time{}));
		width.set(80.);
		(void)take(tree.update(Time{} + 10ms));
		CHECK(snap == 80.);
		CHECK(slow == 20.);
		REQUIRE(tree.animating());
		(void)take(tree.update(Time{} + 110ms));
		CHECK(slow == 50.);
		(void)take(tree.update(Time{} + 210ms));
		CHECK(slow == 80.);
		CHECK_FALSE(tree.animating());
		width.set(20.);
		(void)take(tree.update(Time{} + 220ms, true));
		CHECK(slow == 20.);
		CHECK_FALSE(tree.animating());
	}

	TEST_CASE("changing one observed slot leaves the parent body, sibling ink and hit placement alone")
	{
		Harness h;
		Counters counts;
		Observable a(std::string("One")), b(std::string("Two"));
		auto root = Bar(a, b, &counts).mount();
		auto first = h.solve(root);
		CHECK_FALSE(root.pending());
		CHECK_FALSE(a.set("One"));
		CHECK(take(root.update()) == first->program);
		CHECK(first->size.width == 200);
		CHECK(first->size.height == 32);
		CHECK(first->hit({10, 10}) == (Action{1, 1}));
		CHECK_FALSE(first->hit({100, 10}).has_value());
		CHECK(first->hit({170, 10}) == (Action{1, 2}));
		a.set("Three");
		REQUIRE(root.pending());
		auto second = h.solve(root, first);
		CHECK(counts.parent == 1);
		CHECK(counts.left == 2);
		CHECK(counts.right == 1);
		CHECK(first->program->body == second->program->body);
		auto& old_code = first->children[0]->program->body;
		auto& new_code = second->children[0]->program->body;
		CHECK(old_code != new_code);
		CHECK(old_code->code.data() == new_code->code.data());
		CHECK(old_code->values.data() != new_code->values.data());
		CHECK((old_code->code[0].reads & ir::mounts) == 0);
		CHECK(first->children[0]->ink != second->children[0]->ink);
		CHECK(first->children[0]->metrics != second->children[0]->metrics);
		CHECK(first->metrics == second->metrics);
		CHECK(first->routes == second->routes);
		CHECK(first->children[1] == second->children[1]);
		CHECK(first->size == second->size);
		CHECK(second->hit({170, 10}) == (Action{1, 2}));
		CHECK(h.solve(root, second) == second);

		retinue::paint::Extent size{200, 100};
		retinue::paint::Output window(size);
		Graph graph;
		auto pass = take(window.prepare(take(retinue::paint::Buffer::allocate(size)), {}));
		auto product = std::move(pass).encode(graph, second->ink);
		auto frame = take(test::run(h.pool, std::move(graph), product).second.get());
		CHECK(frame.buffer().pixels()[0] == 0xff102030);
		CHECK(frame.buffer().pixels()[32 * 200] == 0);
	}

	TEST_CASE("typed changes retain independent metric, paint and action products")
	{
		struct caption : View
		{
			Observable<Color> color;
			Observable<unsigned> id;
			Observable<double> opacity;
			caption(Observable<Color> color, Observable<unsigned> id, Observable<double> opacity)
				: color(color), id(id), opacity(opacity)
			{
			}
			bool operator==(caption const&) const = default;
			auto body() const
			{
				return HStack()
				{
					Text("Caption");
					Text("Value").foregroundStyle(color());
				}
				.padding(5).background({0xff102030}).wrap(Handler{{5, id()}}).opacity(opacity());
			}
		};
		struct parent : View
		{
			Observable<Color> color;
			Observable<unsigned> id;
			Observable<double> opacity;
			parent(Observable<Color> color, Observable<unsigned> id, Observable<double> opacity)
				: color(color), id(id), opacity(opacity)
			{
			}
			bool operator==(parent const&) const = default;
			auto body() const
			{
				return VStack()
				{
					caption(color, id, opacity);
				};
			}
		};
		Observable color(Color{0xffff0000});
		Observable id(7u);
		Observable opacity(1.);
		Harness h;
		auto root = parent(color, id, opacity).mount();
		auto first = h.solve(root);
		REQUIRE(first->children[0]->metrics->labels.size() == 2);
		CHECK(first->metrics->labels.empty());
		color.set({0xff00ff00});
		auto recolored = h.solve(root, first);
		CHECK(recolored->children[0]->metrics == first->children[0]->metrics);
		CHECK(recolored->children[0]->routes == first->children[0]->routes);
		CHECK(recolored->ink != first->ink);
		id.set(8u);
		auto rebound = h.solve(root, recolored);
		CHECK(rebound->ink == recolored->ink);
		CHECK(rebound->metrics == recolored->metrics);
		CHECK(rebound->routes == recolored->routes);
		CHECK(rebound->children[0]->routes != recolored->children[0]->routes);
		CHECK(rebound->hit({1, 2}) == (Action{5, 8}));
		CHECK(recolored->hit({1, 2}) == (Action{5, 7}));
		opacity.set(0.);
		auto hidden = h.solve(root, rebound);
		CHECK(hidden->metrics == rebound->metrics);
		CHECK_FALSE(hidden->hit({1, 2}));
		CHECK(hidden->ink->bounds().empty());
	}

	struct Row : View
	{
		int id;
		int* runs;
		Row(int id, int* runs) : id(id), runs(runs) {}
		bool operator==(Row const&) const = default;
		auto body() const
		{
			++*runs;
			return Rectangle{}
			    .fill({0xff134821})
			    .frame({.width = 60, .height = 20})
			    .wrap(Handler{{2, std::uint64_t(id)}});
		}
	};

	TEST_CASE("native branches track only active reads and preserve later children by structural slot")
	{
		struct Menu : View
		{
			Observable<int> page, value;
			int* runs;
			auto body() const
			{
				return Group()
				{
					if (page() == 1)
					{
						Row(value(), runs);
					}
					else if (page() == 2)
					{
						Row(1, runs);
					}
					Row(3, runs);
				};
			}
		};
		Harness h;
		int runs = 0;
		Observable page{0}, value{1};
		auto tree = Menu{.page = page, .value = value, .runs = &runs}.mount();
		auto first = h.solve(tree);
		value.set(4);
		CHECK_FALSE(tree.pending());
		page.set(1);
		auto more = h.solve(tree, first);
		REQUIRE(more->children.size() == 2);
		CHECK(more->children[1] == first->children[0]);
		CHECK(more->hit({4, 22}) == (Action{2, 3}));
		CHECK(runs == 2);
		value.set(1);
		auto changed = h.solve(tree, more);
		CHECK(changed->hit({4, 2}) == (Action{2, 1}));
		page.set(2);
		auto swapped = h.solve(tree, changed);
		CHECK(swapped->children[0]->program->identity != changed->children[0]->program->identity);
		CHECK(swapped->children[1] == first->children[0]);
		value.set(2);
		CHECK_FALSE(tree.pending());
		page.set(0);
		CHECK(h.solve(tree, swapped)->size == first->size);
	}

	struct Rows : View
	{
		Observable<std::vector<int>> order;
		int* runs;
		Rows(Observable<std::vector<int>> order, int* runs) : order(order), runs(runs) {}
		bool operator==(Rows const&) const = default;
		auto body() const
		{
			VStack({.spacing = 1})
			{
				ForEach(order(), \.self)
				{
					id in
					Row(id, runs);
				};
			};
		}
	};

	TEST_CASE("relative key paths and Identifiable keep row state independent of the current index")
	{
		struct Record
		{
			std::string id;
			int value;
			bool operator==(Record const&) const = default;
		};
		struct Item
		{
			Record owner;
			std::string const& id() const
			{
				return owner.id;
			}
			bool operator==(Item const&) const = default;
		};
		static_assert(Identifiable<Record> && Identifiable<Item> && !Identifiable<int>);
		struct List : View
		{
			Observable<std::vector<Item>> items;
			int* runs;
			bool automatic;
			auto body() const
			{
				auto make = [&](Item const& item, unsigned index)
				{
					CHECK(items()[index] == item);
					return Row(item.owner.value, runs);
				};
				VStack()
				{
					if (automatic)
					{
						ForEach(items())
						{
							item, index in
							make(item, index);
						};
					}
					else
					{
						ForEach(items(), \.owner.id)
						{
							item, index in
							make(item, index);
						};
					}
				};
			}
		};
		Harness h;
		Item a{{"first", 1}}, b{{"second", 2}}, c{{"third", 3}};
		for (bool automatic : {true, false})
		{
			Observable items(std::vector{a, b});
			int runs{};
			auto root = List{.items = items, .runs = &runs, .automatic = automatic}.mount();
			auto first = h.solve(root);
			items.set({b, c, a});
			auto moved = h.solve(root, first);
			CHECK(runs == 3);
			CHECK(first->children[0] == moved->children[2]);
			CHECK(first->children[1] == moved->children[0]);
			CHECK(moved->hit({8, 5}) == (Action{2, 2}));
			items.set({a, Item{{"first", 4}}});
			CHECK_FALSE(root.update().has_value());
		}
	}

	TEST_CASE("a keyed reorder changes placement, not component identity or accepted actions")
	{
		Harness h;
		int runs = 0;
		Observable order(std::vector{1, 2, 3});
		auto root = Rows(order, &runs).mount();
		auto first = h.solve(root);
		order.set({3, 1, 2});
		auto next = h.solve(root, first);
		CHECK(runs == 3);
		CHECK(first->children[2] == next->children[0]);
		CHECK(first->hit({8, 5}) == (Action{2, 1}));
		CHECK(next->hit({8, 5}) == (Action{2, 3}));
		order.set({3, 3});
		CHECK_FALSE(root.update().has_value());
		order.set({3, 4});
		auto recovered = h.solve(root, next);
		CHECK(recovered->hit({8, 25}) == (Action{2, 4}));
		order.set({4});
		auto single = h.solve(root, recovered);
		CHECK(single->size == (Size{60, 20}));
		CHECK(single->hit({8, 5}) == (Action{2, 4}));
		order.set({});
		auto empty = h.solve(root, single);
		CHECK(empty->size == Size{});
		CHECK_FALSE(empty->hit({8, 5}));
		for (auto& item : {first, next, recovered, single, empty})
		{
			auto& body = *item->program->body;
			REQUIRE(body.size() == 2);
			CHECK(body.code.data() == first->program->body->code.data());
			REQUIRE(body[1].op.get<ir::Mount>());
			CHECK(body[1].op.get<ir::Mount>()->count == item->children.size());
		}
	}

	TEST_CASE("a keyed result block has one site per sibling and no spacing for absent rows")
	{
		struct Menu : View
		{
			Observable<std::vector<int>> order;
			int* runs;
			auto body() const
			{
				return HStack({.spacing = 3})
				{
					ForEach(
						order(), [](int id) { return id; },
						[&](int id)
						{
							return Group()
							{
								if (id != 2)
								{
									Row(id, runs);
									Row(id + 10, runs);
								}
							};
						});
					Row(5, runs);
				};
			}
		};
		Harness h;
		int runs = 0;
		Observable order(std::vector{1, 2, 3});
		auto root = Menu{.order = order, .runs = &runs}.mount();
		auto first = h.solve(root);
		CHECK(first->size == (Size{312, 20}));
		CHECK(first->hit({65, 1}) == (Action{2, 11}));
		CHECK(first->hit({127, 1}) == (Action{2, 3}));
		order.set({3, 1});
		auto second = h.solve(root, first);
		CHECK(second->size == first->size);
		CHECK(second->hit({65, 1}) == (Action{2, 13}));
		CHECK(runs == 5);
		order.set({2});
		auto last = h.solve(root, second);
		CHECK(last->size == (Size{60, 20}));
		CHECK(last->hit({1, 1}) == (Action{2, 5}));
		CHECK(runs == 5);
	}

	TEST_CASE("conditional and nested collections splice into their containing stack without aliasing keys")
	{
		struct Strip : View
		{
			Observable<std::vector<int>> order;
			int* runs;
			auto body() const
			{
				return HStack({.spacing = 3})
				{
					if (!order().empty())
					{
						Row(9, runs);
						ForEach(
							order(), [](int id) { return id; },
							[&](int group)
							{
								return ForEach(
									std::vector{0, 1}, [](int id) { return id; },
									[&](int local) { return Row(10 + group * 2 + local, runs); });
							});
					}
					Row(8, runs);
				};
			}
		};
		Harness h;
		int runs = 0;
		Observable order(std::vector{0, 1});
		auto tree = Strip{.order = order, .runs = &runs}.mount();
		auto first = h.solve(tree);
		REQUIRE(first->children.size() == 6);
		CHECK(first->size == (Size{375, 20}));
		CHECK(first->hit({64, 1}) == (Action{2, 10}));
		CHECK(first->hit({190, 1}) == (Action{2, 12}));
		order.set({1, 0});
		auto next = h.solve(tree, first);
		REQUIRE(next->children.size() == 6);
		CHECK(next->children[1] == first->children[3]);
		CHECK(next->children[3] == first->children[1]);
		CHECK(next->hit({64, 1}) == (Action{2, 12}));
		CHECK(runs == 6);
		order.set({});
		auto empty = h.solve(tree, next);
		CHECK(empty->size == (Size{60, 20}));
		REQUIRE(empty->children.size() == 1);
		CHECK(empty->children[0] == first->children[5]);
	}

	TEST_CASE("empty sites take no stack spacing and dynamic ranges share one ordered layout and hit stream")
	{
		struct ribbon : View
		{
			Observable<bool> show;
			int* runs;
			ribbon(Observable<bool> show, int* runs) : show(show), runs(runs) {}
			bool operator==(ribbon const&) const = default;
			auto body() const
			{
				return HStack({.spacing = 3})
				{
					if (show())
					{
						Row(1, runs);
					}
					ForEach(std::vector{2, 3}, [](int id) { return id; }, [&](int id) { return Row(id, runs); });
					Row(4, runs);
				};
			}
		};
		Harness h;
		int runs = 0;
		Observable show(false);
		auto root = ribbon(show, &runs).mount();
		auto hidden = h.solve(root);
		CHECK(hidden->size == (Size{186, 20}));
		CHECK(hidden->hit({1, 1}) == (Action{2, 2}));
		CHECK_FALSE(hidden->hit({62, 1}));
		CHECK(hidden->hit({127, 1}) == (Action{2, 4}));
		show.set(true);
		auto visible = h.solve(root, hidden);
		CHECK(visible->size == (Size{249, 20}));
		CHECK(visible->hit({64, 1}) == (Action{2, 2}));
		CHECK(visible->program->body->code.data() == hidden->program->body->code.data());
		CHECK(visible->children[3] == hidden->children[2]);
		CHECK(runs == 4);
	}

	TEST_CASE("removed and inactive branches no longer invalidate their old owner")
	{
		struct dynamic : View
		{
			Observable<bool> show;
			Observable<std::string> label;
			Counters* c;
			dynamic(Observable<bool> show, Observable<std::string> label, Counters* c) : show(show), label(label), c(c)
			{
			}
			bool operator==(dynamic const&) const = default;
			auto body() const
			{
				++c->parent;
				return VStack()
				{
					if (show())
					{
						Field(label, &c->left, 1);
					}
					Field(label, &c->right, 2);
				};
			}
		};
		Counters calls;
		Observable show(true);
		Observable label(std::string("name"));
		auto root = dynamic(show, label, &calls).mount();
		auto first = take(root.update());
		show.set(false);
		auto second = take(root.update());
		REQUIRE(second->children.size() == 1);
		CHECK(first->children[1] == second->children[0]);
		label.set("new");
		auto third = take(root.update());
		CHECK(third->children.size() == 1);
		CHECK(calls.left == 1);
		CHECK(calls.right == 2);
		CHECK(calls.parent == 2);
		CHECK_FALSE(root.pending());
	}

	TEST_CASE("a hidden slot skips model reads in its argument list, including after removal")
	{
		struct page : View
		{
			Observable<bool> enabled;
			Observable<int> price;
			int* runs;
			page(Observable<bool> enabled, Observable<int> price, int* runs)
				: enabled(enabled), price(price), runs(runs)
			{
			}
			bool operator==(page const&) const = default;
			auto body() const
			{
				return VStack()
				{
					if (enabled())
					{
						Row(price(), runs);
					}
					Row(9, runs);
				};
			}
		};
		Observable enabled(false);
		Observable price(1);
		int runs{};
		auto root = page(enabled, price, &runs).mount();
		auto hidden = take(root.update());
		price.set(2);
		CHECK_FALSE(root.pending());
		enabled.set(true);
		auto shown = take(root.update());
		REQUIRE(shown->children.size() == 2);
		CHECK(shown->children.back() == hidden->children.back());
		price.set(3);
		CHECK(root.pending());
		REQUIRE(root.update());
		enabled.set(false);
		auto removed = take(root.update());
		CHECK(removed->body->code.data() == shown->body->code.data());
		CHECK(removed->children == hidden->children);
		price.set(4);
		CHECK_FALSE(root.pending());
		CHECK(runs == 3);
	}

	TEST_CASE("conditional property reads detach even when component identity stays fixed")
	{
		struct caption : View
		{
			Observable<bool> alternate;
			Observable<std::string> a;
			Observable<std::string> b;
			caption(Observable<bool> alternate, Observable<std::string> a, Observable<std::string> b)
				: alternate(alternate), a(a), b(b)
			{
			}
			bool operator==(caption const&) const = default;
			auto body() const
			{
				return Text(alternate() ? b() : a());
			}
		};
		Observable a(std::string("a")), b(std::string("b"));
		Observable use_b(false);
		auto root = caption(use_b, a, b).mount();
		REQUIRE(root.update().has_value());
		b.set("inactive");
		CHECK_FALSE(root.pending());
		use_b.set(true);
		REQUIRE(root.update().has_value());
		a.set("inactive");
		CHECK_FALSE(root.pending());
		b.set("active");
		CHECK(root.pending());
	}

	struct Item
	{
		std::uint64_t id;
		int* runs;
		bool operator==(Item const&) const = default;
	};

	struct Cell : View
	{
		Item item;
		Cell(Item item) : item(item) {}
		bool operator==(Cell const&) const = default;
		auto body() const
		{
			++*item.runs;
			return Rectangle{}.fill({0xff203040}).wrap(Handler{{3, item.id}});
		}
	};

	TEST_CASE("an anchored child receives the inset area through a mount just like inline content")
	{
		Harness h;
		int runs = 0;
		auto inlineTree = Rectangle{}.fill({0xff203040}).anchored({}, {80, 48}, 4).layoutScale(1).mount();
		auto mounted = Cell({0, &runs}).anchored({}, {80, 48}, 4).layoutScale(1).mount();
		auto direct = h.solve(inlineTree);
		auto first = h.solve(mounted);
		REQUIRE(first->children.size() == 1);
		CHECK(first->children[0]->size == (Size{72, 40}));
		CHECK(first->ink->bounds() == direct->ink->bounds());
		CHECK_FALSE(first->hit({77, 6}));
		auto resized = h.solve(mounted, first, {300, 125});
		CHECK(resized == first);
	}

	TEST_CASE("mounts forward only the proposal axes read by the subtree")
	{
		struct Bar : View
		{
			auto body() const
			{
				return Rectangle{}.fill({0xff203040}).width(40);
			}
		};
		struct Parent : View
		{
			auto body() const
			{
				return Bar{};
			}
		};
		Harness h;
		auto tree = Parent{}.mount();
		auto first = h.solve(tree);
		CHECK(first->size == (Size{40, 100}));
		auto wider = h.solve(tree, first, {310, 100});
		CHECK(wider == first);
		auto taller = h.solve(tree, wider, {310, 125});
		CHECK(taller->size == (Size{40, 125}));
		auto flexible = HStack()
		{
			Bar{};
			Spacer();
		}
		.layoutScale(1).mount();
		auto row = h.solve(flexible);
		CHECK(row->size.width == 200);
		CHECK(h.solve(flexible, row, {310, 100})->size.width == 310);
	}

	TEST_CASE("a captured lazy grid builder depends on its interval, not every offset")
	{
		Harness h;
		int runs = 0, keys = 0, builds = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned i = 0; i < 20; ++i) data->push_back({i, &runs});
		Scroll scroll;
		Observable bias(0u);
		GridLayout style{{208, 95}, {100, 30}};
		auto tree = LazyVGrid(
			style, scroll, Collection<Item>(data),
			[count = &keys](Item entry)
			{
				++*count;
				return entry.id;
			},
			[count = &builds, bias](Item entry)
			{
				++*count;
				entry.id += bias();
				return Cell(entry);
			}).mount();
		auto first = h.solve(tree);
		REQUIRE(builds == 8);
		for (int y = 1; y <= 20; ++y)
		{
			scroll.set(y);
			auto moved = h.solve(tree, first);
			CHECK(moved->children.front() == first->children.front());
		}
		CHECK(keys == 8);
		CHECK(builds == 8);
		CHECK(runs == 8);
		bias.set(100u);
		auto changed = h.solve(tree, first);
		CHECK(changed->hit({5, 1}) == (Action{3, 100}));
		scroll.set(31.);
		auto crossed = h.solve(tree, changed);
		CHECK(crossed->hit({5, 1}) == (Action{3, 102}));
		CHECK(crossed->children[0]->children[0] == changed->children[0]->children[2]);
		bias.set(200u);
		CHECK(h.solve(tree, crossed)->hit({5, 1}) == (Action{3, 202}));
	}

	TEST_CASE("a sliding grid only builds the interval difference, including reversals and partial rows")
	{
		Harness h;
		int runs = 0, keys = 0, builds = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned id = 0; id < 19; ++id) data->push_back({id, &runs});
		Scroll y;
		auto tree = LazyVGrid(
			GridLayout{{208, 90}, {100, 30}}, y, Collection<Item>(data),
			[count = &keys](Item entry)
			{
				++*count;
				return entry.id;
			},
			[count = &builds](Item entry, Size)
			{
				++*count;
				return Cell(entry);
			}).mount();
		auto first = h.solve(tree);
		CHECK(builds == 6);
		y.set(1);
		auto partial = h.solve(tree, first);
		CHECK(builds == 8);
		y.set(30);
		auto shifted = h.solve(tree, partial);
		CHECK(builds == 8);
		CHECK(shifted->children[0]->children[0] == first->children[0]->children[2]);
		y.set(60);
		auto skipped = h.solve(tree, shifted);
		CHECK(builds == 10);
		y.set(90);
		auto latest = h.solve(tree, shifted);
		CHECK(builds == 12);
		CHECK(latest->children[0]->children[0] == shifted->children[0]->children[4]);
		CHECK(latest->hit({5, 5}) == (Action{3, 6}));
		y.set(60);
		auto reversed = h.solve(tree, latest);
		CHECK(builds == 14);
		CHECK(reversed->children[0]->children[2] == latest->children[0]->children[0]);
		CHECK(reversed->children[0]->children[0] != skipped->children[0]->children[0]);
		y.set(210);
		auto bottom = h.solve(tree, reversed);
		CHECK(builds == 19);
		CHECK(keys == builds);
		CHECK(runs == builds);
		CHECK(bottom->hit({5, 65}) == (Action{3, 18}));
		CHECK_FALSE(bottom->hit({105, 65}));
	}

	TEST_CASE("a shifted grid row keeps its observer and action but a departed row releases both")
	{
		struct Row : View
		{
			Observable<unsigned> number;
			unsigned* result;
			auto body() const
			{
				auto n = number();
				return Button([n, result = result] { *result = n; })
				{
					Rectangle{}.fill({0xff203040});
				};
			}
		};
		Harness h;
		unsigned result = 0, builds = 0;
		auto values = std::make_shared<std::vector<Observable<unsigned>>>();
		for (unsigned i = 0; i < 4; ++i) values->emplace_back(i);
		Collection<unsigned> data = std::make_shared<std::vector<unsigned>>(std::vector{0u, 1u, 2u, 3u});
		Scroll y;
		auto tree = LazyVGrid(GridLayout{{108, 60}, {100, 30}}, y, data, \.self,
			[values, count = &builds, out = &result](unsigned i)
			{
				++*count;
				return Row{.number = (*values)[i], .result = out};
			}).mount();
		auto first = h.solve(tree);
		auto leaving = first->hit({1, 1});
		auto staying = first->hit({1, 31});
		REQUIRE(leaving);
		REQUIRE(staying);
		y.set(30);
		auto shifted = h.solve(tree, first);
		CHECK(builds == 3);
		CHECK_FALSE(tree.activate(*leaving));
		CHECK(shifted->hit({1, 1}) == staying);
		(*values)[0].set(10);
		CHECK_FALSE(tree.pending());
		(*values)[1].set(42);
		REQUIRE(tree.pending());
		auto updated = h.solve(tree, shifted);
		CHECK(builds == 3);
		CHECK(updated->hit({1, 1}) == staying);
		REQUIRE(tree.activate(*staying));
		CHECK(result == 42);
	}

	TEST_CASE("a replacement grid row can take over the last live image lease")
	{
		struct Provider final : ImageProvider
		{
			mutable std::weak_ptr<Observable<Pixels> const> current;
			mutable unsigned requests{};
			Lease resolve(unsigned) const override
			{
				if (auto slot = current.lock()) return slot;
				++requests;
				auto slot = std::make_shared<Observable<Pixels>>(nullptr);
				current = slot;
				return slot;
			}
		};
		struct Tile : View
		{
			ImageResource resource;
			auto body() const
			{
				return Image(resource).resizable().frame({.width = 32, .height = 32});
			}
		};
		Harness h;
		auto shared = std::make_shared<Provider>(), other = std::make_shared<Provider>();
		Collection<unsigned> data = std::make_shared<std::vector<unsigned>>(std::vector{0u, 1u, 2u});
		Scroll y;
		auto tree = LazyVGrid(
			GridLayout{{40, 32}, {32, 32}}, y, data, [](unsigned i) { return i; },
			[shared, other](unsigned i)
			{
				return Tile{.resource = i < 2 ? shared : other};
			}).mount();
		auto first = h.solve(tree);
		REQUIRE(shared->requests == 1);
		y.set(32);
		auto second = h.solve(tree, first);
		CHECK(shared->requests == 1);
		CHECK_FALSE(shared->current.expired());
		y.set(64);
		h.solve(tree, second);
		CHECK(shared->current.expired());
		CHECK(other->requests == 1);
	}

	TEST_CASE("new grid data moves the matching layout by identity even across a simultaneous scroll")
	{
		struct Cards : View
		{
			Observable<Collection<Item>> data;
			Scroll scroll;
			auto body() const
			{
				LazyVGrid(GridLayout{{108, 90}, {100, 30}}, scroll, data(), [](Item i) { return Cell(i); });
			}
		};
		int runs = 0;
		auto rows = [&](unsigned a, unsigned b, unsigned c, unsigned d) -> Collection<Item>
		{
			auto data = std::make_shared<std::vector<Item>>();
			for (auto id : {a, b, c, d}) data->push_back({id, &runs});
			return data;
		};
		Harness h;
		Observable data(rows(0, 1, 2, 3));
		Scroll y;
		auto tree = Cards{.data = data, .scroll = y}.mount();
		auto first = h.solve(tree);
		y.set(30);
		data.set(rows(3, 2, 0, 1));
		auto moved = h.solve(tree, first);
		CHECK(runs == 3);
		CHECK(moved->hit({5, 5}) == (Action{3, 2}));
		CHECK(moved->hit({5, 35}) == (Action{3, 0}));
		CHECK(moved->hit({5, 65}) == (Action{3, 1}));
		auto& before = first->children.at(0)->children.at(0)->children;
		auto& after = moved->children.at(0)->children.at(0)->children;
		REQUIRE(before.size() == 3);
		REQUIRE(after.size() == 3);
		CHECK(after[0] == before[2]);
		CHECK(after[1] == before[0]);
		CHECK(after[2] == before[1]);
	}

	TEST_CASE("sliding checks entering keys against survivors and recovers after a rejected interval")
	{
		Harness h;
		int runs = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (auto i : {0u, 1u, 1u, 2u}) data->push_back({i, &runs});
		Scroll y;
		auto tree = LazyVGrid(GridLayout{{108, 60}, {100, 30}}, y, Collection<Item>(data), \.id,
			[](Item i)
			{
				return Cell(i);
			}).mount();
		auto first = h.solve(tree);
		y.set(30);
		CHECK_FALSE(tree.update());
		y.set(60);
		auto recovered = h.solve(tree, first);
		CHECK(recovered->hit({5, 35}) == (Action{3, 2}));
	}

	TEST_CASE("new grid captures replace the builder but not the metrics of an earlier presentation")
	{
		struct Cards : View
		{
			Collection<Item> data;
			Scroll scroll;
			Observable<unsigned> offset;
			Observable<double> height;
			auto body() const
			{
				return LazyVGrid({.viewport = {104, 20}, .minimum_cell = {100, height()}, .track = 4}, scroll, data,
					&Item::id,
					[base = offset()](Item value)
					{
						value.id += base;
						return Cell(value);
					});
			}
		};
		Harness h;
		int runs = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned i = 0; i < 4; ++i) data->push_back({i, &runs});
		std::optional<GridRange> accepted;
		auto scroll = Scroll{}.onScrollGeometryChange(
			&ScrollGeometry::visibleItems, [&accepted](std::optional<GridRange> range) { accepted = range; });
		Observable base(0u);
		Observable height(10.);
		auto tree = Cards{.data = data, .scroll = scroll, .offset = base, .height = height}.mount();
		auto first = h.solve(tree);
		base.set(20);
		auto rebound = h.solve(tree, first);
		CHECK(rebound->hit({1, 1}) == (Action{3, 20}));
		height.set(20.);
		auto resized = h.solve(tree, rebound);
		CHECK_FALSE(accepted);
		rebound->publishScroll(tree);
		CHECK(accepted == (GridRange{0, 2}));
		resized->publishScroll(tree);
		CHECK(accepted == (GridRange{0, 1}));
	}

	TEST_CASE("a measured sibling determines the lazy interval before mounting even on the first frame")
	{
		struct Header : View
		{
			Observable<double> height;
			int* runs;
			bool operator==(Header const&) const = default;
			auto body() const
			{
				++*runs;
				return Rectangle{}.fill({0xffffffff}).frame({.width = 104, .height = height()});
			}
		};
		Harness h;
		int visits = 0, heads = 0, builders = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned id = 0; id < 500; ++id) data->push_back({id, &visits});
		Observable height(20.);
		Scroll y;
		auto grid = [data, y, calls = &builders](Size slot)
		{
			++*calls;
			return LazyVGrid({.viewport = slot, .minimum_cell = {50, 16}, .track = 4}, y, Collection<Item>(data),
				&Item::id, [](auto item) { return Cell(item); });
		};
		auto tree = FittingLayout(
			RemainingColumn{.size = {104, 72}, .spacing = 4}, grid, Header{.height = height, .runs = &heads})
		                .mount();
		auto first = h.solve(tree);
		CHECK(first->size == (Size{104, 72}));
		CHECK(visits == 6);
		REQUIRE(first->scroll_at({2, 24}));
		CHECK(first->scroll_at({2, 24})->viewport.height == 48);
		auto allocation = (*first->program->body)[0].op.get<ir::Arrangement>();
		REQUIRE(allocation);
		CHECK(first->children[0]->metrics == allocation->measured[0]->metrics);
		y.set(16);
		auto moved = h.solve(tree, first);
		CHECK(moved->children[0] == first->children[0]);
		CHECK(visits == 8);
		CHECK(heads == 1);
		CHECK(builders == 1);
		CHECK(moved->hit({2, 24}) == (Action{3, 2}));
		height.set(36);
		auto taller = h.solve(tree, moved);
		CHECK(heads == 2);
		CHECK(builders == 2);
		CHECK(visits == 8);
		CHECK_FALSE(taller->scroll_at({2, 39}));
		REQUIRE(taller->scroll_at({2, 40}));
		CHECK(taller->scroll_at({2, 40})->viewport.height == 32);
		CHECK(taller->hit({2, 40}) == (Action{3, 2}));
		CHECK(taller->hit({2, 71}) == (Action{3, 4}));
		CHECK_FALSE(taller->hit({2, 72}));
	}

	struct CappedColumn
	{
		static constexpr unsigned measurementOrder[]{1, 0};
		static constexpr unsigned contentIndex = 2;

		Proposal proposal(unsigned index, auto const& sizes) const
		{
			if (index == 1) return {104, {}};
			return {104, 64 - sizes[1].height};
		}
		Allocation<2> place(auto const& sizes) const
		{
			auto top = sizes[0].height + sizes[1].height;
			return {{104, 96}, {Point{}, Point{0, sizes[0].height}}, {0, top, 104, 96 - top}};
		}
	};

	TEST_CASE("a fitting scroll measures once at its cap and yields unused space to the first lazy interval")
	{
		Harness h;
		int visits = 0, builders = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned id = 0; id < 500; ++id) data->push_back({id, &visits});
		Observable footer(24.);
		struct Footer : View
		{
			Observable<double> height;
			auto body() const
			{
				Rectangle{}.fill({0xffffffff}).height(height()).wrap(Handler{{2}});
			}
		};
		auto grid = [data, calls = &builders, y = Scroll{}](Size slot)
		{
			++*calls;
			return LazyVGrid({.viewport = slot, .minimum_cell = {100, 16}, .track = 4}, y, Collection<Item>(data),
				&Item::id, [](auto item) { return Cell(item); });
		};
		auto tree = FittingLayout(CappedColumn{})
		{
			ScrollView({.limit = {104, 96}, .track = 4, .fit = ScrollFit::overflow}, {})
			{
				Text("Measured").frame({.width = 100, .height = 48}).wrap(Handler{{1}});
			};
			Footer{.height = footer};
		}
		.content(grid).environment<FontFamilies>(h.fonts).mount();
		auto first = h.solve(tree);
		REQUIRE(first->scroll_at({5, 39}));
		CHECK(first->scroll_at({5, 39})->maximum == 8);
		CHECK(first->hit({5, 39}) == (Action{1}));
		CHECK(first->hit({5, 40}) == (Action{2}));
		CHECK(first->hit({5, 64}) == (Action{3, 0}));
		CHECK(visits == 2);
		CHECK(builders == 1);

		footer.set(8);
		auto next = h.solve(tree, first);
		CHECK_FALSE(next->scroll_at({5, 47}));
		CHECK(next->hit({5, 47}) == (Action{1}));
		CHECK(next->hit({5, 48}) == (Action{2}));
		CHECK(next->hit({5, 56}) == (Action{3, 0}));
		CHECK(next->hit({5, 95}) == (Action{3, 2}));
		CHECK(visits == 3);
		CHECK(builders == 2);
	}

	TEST_CASE("the editor between adaptive controls keeps its draft, target and traversal order on wrap")
	{
		struct Bar : View
		{
			Observable<double> available;
			TextInput input;
			auto body() const
			{
				auto edge = [](unsigned id, double width)
				{
					return Rectangle{}
					    .fill({0xffffffff})
					    .frame({.width = width, .height = 20})
					    .wrap(Handler{{5, id}, Role::button});
				};
				return FittingLayout(
					AdaptiveRow{.width = available(), .minimum = {60, 20}, .spacing = 4, .lineSpacing = 6},
					[field = input](Size slot) { return TextField(field).frame({slot.width, slot.height}); },
					edge(1, 40), edge(2, 20));
			}
		};
		Harness h;
		Observable width(128.);
		TextInput edit;
		edit.focus(true);
		REQUIRE(edit.preedit("typing"));
		auto tree = Bar{.available = width, .input = edit}.layoutScale(1.25).mount();
		auto row = h.solve(tree);
		CHECK(row->size == (Size{160, 25}));
		auto field = row->pick({60, 10}).control;
		REQUIRE(field);
		CHECK(field->target.handler.role == Role::editor);
		auto left = row->tab({}, false);
		REQUIRE(left);
		auto middle = row->tab(left->target, false);
		REQUIRE(middle);
		CHECK(middle->target == field->target);
		auto right = row->tab(middle->target, false);
		REQUIRE(right);
		CHECK(right->target.handler.action == (Action{5, 2}));
		width.set(127.75);
		auto wrapped = h.solve(tree, row);
		CHECK(wrapped->size.height == 57.5);
		CHECK_FALSE(wrapped->hit({60, 10}));
		auto moved = wrapped->pick({60, 34}).control;
		REQUIRE(moved);
		CHECK(moved->target == field->target);
		CHECK(edit.composing());
		width.set(128.);
		auto restored = h.solve(tree, wrapped);
		auto back = restored->pick({60, 10}).control;
		REQUIRE(back);
		CHECK(back->target == field->target);
		CHECK(edit.composing());
	}

	TEST_CASE("scaled grid resolves content before selecting rows and keeps offsets in surface units")
	{
		Harness h;
		int visits = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned id = 0; id < 12; ++id) data->push_back({id, &visits});
		Observable y(0.);
		GridLayout style{.viewport = {104, 48}, .minimum_cell = {50, 16}, .track = 4};
		auto tree = LazyVGrid(style, y, Collection<Item>(data), &Item::id,
			[](auto item, Size cell)
			{
				CHECK(cell == (Size{50, 16}));
				return Cell(item);
			})
		                .layoutScale(1.5)
		                .mount();
		auto first = h.solve(tree);
		CHECK(first->size == (Size{156, 72}));
		CHECK(visits == 6);
		CHECK(first->hit({76, 25}) == (Action{3, 3}));
		auto area = first->scroll_at({3, 3});
		REQUIRE(area);
		CHECK(area->maximum == 72);
		CHECK(area->track.width == 6);
		y.set(24);
		auto moved = h.solve(tree, first);
		CHECK(visits == 8);
		CHECK(moved->hit({76, 1}) == (Action{3, 3}));
		CHECK(moved->hit({76, 71}) == (Action{3, 7}));
	}

	TEST_CASE("accepted grid intervals follow scale, parent clips, gaps and a partial last row")
	{
		Harness h;
		int visits = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned i = 0; i < 9; ++i) data->push_back({i, &visits});
		std::vector<GridRange> seen;
		unsigned samples = 0;
		auto scroll = Scroll{}
		                  .onScrollGeometryChange([&samples](ScrollGeometry const&) { ++samples; })
		                  .onScrollGeometryChange(&ScrollGeometry::visibleItems,
							  [&seen](std::optional<GridRange> range)
							  {
								  REQUIRE(range);
								  seen.push_back(*range);
							  });
		GridLayout grid{
			.viewport = {104, 40}, .minimum_cell = {50, 16}, .gap = {0, 4}, .inset = {.top = 4}, .track = 4};
		auto tree = LazyVGrid(grid, scroll, Collection<Item>(data), &Item::id, [](auto entry) { return Cell(entry); })
		                .frame({.width = 104, .height = 20, .alignment = Alignment::topLeading})
		                .clipped()
		                .layoutScale(1.5)
		                .mount();
		auto first = h.solve(tree);
		CHECK(seen.empty());
		first->publishScroll(tree);
		first->publishScroll(tree);
		REQUIRE(seen.size() == 1);
		CHECK(seen.back() == (GridRange{0, 2}));
		scroll.set(2);
		auto within = h.solve(tree, first);
		within->publishScroll(tree);
		CHECK(samples == 2);
		CHECK(seen.size() == 1);
		scroll.set(30);
		auto second = h.solve(tree, within);
		second->publishScroll(tree);
		REQUIRE(seen.size() == 2);
		CHECK(seen.back() == (GridRange{2, 4}));
		scroll.set(90);
		auto last = h.solve(tree, second);
		last->publishScroll(tree);
		CHECK(seen.back() == (GridRange{6, 8}));
		CHECK((retinue::ui::detail::GridRows{4, 20, 4, 2, 9}.visible(60, 100)) == (GridRange{6, 9}));
		CHECK((retinue::ui::detail::GridRows{4, 20, 4, 2, 9}.visible(29, 29)) == (GridRange{2, 2}));
	}

	TEST_CASE("a keyed replacement preserves the clipped row without seizing wheel or thumb input")
	{
		Harness h;
		int runs = 0;
		auto items = std::make_shared<std::vector<Item>>();
		for (unsigned i = 0; i < 20; ++i) items->push_back({i, &runs});
		ScrollGeometry accepted{};
		Scroll scroll = Scroll{}.onScrollGeometryChange([&](ScrollGeometry frame) { accepted = frame; });
		GridLayout spec{
			.viewport = {104, 40}, .minimum_cell = {50, 16}, .gap = {0, 4}, .inset = {.top = 4}, .track = 4};
		auto root = LazyVGrid(spec, scroll, Collection<Item>(items), &Item::id, [](auto entry) { return Cell(entry); })
		                .layoutScale(1.5)
		                .mount();
		auto top = h.solve(root);
		top->publishScroll(root);
		auto next = *items;
		next.insert(next.begin(), {{20, &runs}, {21, &runs}});
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 0.);
		scroll.set(41.5);
		auto scrolled = h.solve(root, top);
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 41.5);
		scrolled->publishScroll(root);
		REQUIRE(accepted.visibleItems);
		CHECK(accepted.visibleItems->first == 2);
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 71.5);
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 71.5);
		scroll.set(41.5);
		auto area = scrolled->scroll_at({4, 6});
		REQUIRE(area);
		REQUIRE(scroll.grab(*area, {area->thumb.x + 1, area->thumb.y + 1}));
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 41.5);
		scroll.release();
		scroll.wheel(1, area->maximum, Scroll::Time{});
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll.moving());
		CHECK(scroll() == 41.5);
		scroll.set(41.5);
		next.erase(next.begin() + 4);
		scroll.preservePosition(accepted, *items, next, &Item::id);
		CHECK(scroll() == 41.5);
		scroll.preservePosition(accepted, *items, std::vector<Item>{{2, &runs}}, &Item::id);
		CHECK(scroll() == 0.);
	}

	TEST_CASE("a grid moves one group between crossings and remounts only the arriving row")
	{
		Harness h;
		int runs = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (std::uint64_t id = 0; id < 10000; ++id) data->push_back({id, &runs});
		Observable y(0.);
		GridLayout style{{208, 95}, {100, 30}, {0, 0}, {.bottom = 9}};
		auto root =
			LazyVGrid(style, y, Collection<Item>(data), &Item::id, [](auto entry) { return Cell(entry); }).mount();
		auto top = h.solve(root);
		REQUIRE(runs == 8);
		REQUIRE(top->children.size() == 1);
		CHECK(top->hit({5, 31}) == (Action{3, 2}));
		auto thumb = top->pick({202, 2});
		REQUIRE(thumb.control);
		CHECK(thumb.control->target.handler.role == Role::thumb);
		REQUIRE(root.scroll(thumb.control->target.handler.action));
		CHECK_FALSE(top->hit({205, 50}).has_value());
		y.set(11.5);
		auto moved = h.solve(root, top);
		CHECK(runs == 8);
		CHECK(moved->metrics == top->metrics);
		CHECK(moved->children.front() == top->children.front());
		CHECK(moved->hit({5, 19}) == (Action{3, 2}));
		CHECK_FALSE(moved->hit({5, -1}).has_value());
		y.set(31.);
		auto crossed = h.solve(root, moved);
		CHECK(runs == 10);
		CHECK(crossed->children.front()->children.front() == top->children.front()->children[2]);
		auto& initial = top->children.front()->program->body;
		CHECK(initial->size() == 2);
		CHECK(initial->code.data() == crossed->children.front()->program->body->code.data());
		auto scrolling = crossed->scroll_at({80, 40});
		REQUIRE(scrolling.has_value());
		y.set(scrolling->maximum);
		auto bottom = h.solve(root, crossed);
		CHECK_FALSE(bottom->hit({70, 90}).has_value());
		CHECK(bottom->hit({150, 84}) == (Action{3, 9999}));
		CHECK(runs <= 18);
	}

	TEST_CASE("arriving grid cells resolve dependent decorations without a task per mounted wrapper")
	{
		struct Card : View
		{
			unsigned id;
			bool operator==(Card const&) const = default;

			auto body() const
			{
				return Rectangle{}
				    .fill({0xff202020})
				    .frame({.width = 100, .height = 30})
				    .wrap(Handler{{41, id}})
				    .background()
				{
					Rectangle{}.fill({0xff303030});
				}
				.overlay(Alignment::bottomTrailing)
				{
					Rectangle{}.fill({0xff008800}).frame({.width = 10, .height = 8}).wrap(Handler{{42, id}});
				};
			}
		};
		Harness h;
		auto rows = std::make_shared<std::vector<unsigned>>();
		for (unsigned id = 0; id < 32; ++id) rows->push_back(id);
		Observable y(0.);
		auto tree = LazyVGrid(
			GridLayout{{208, 90}, {100, 30}}, y, Collection<unsigned>(rows), [](unsigned id) { return id; },
			[](unsigned id)
			{
				return Card{.id = id};
			}).mount();
		auto solve = [&](Layout prior)
		{
			Graph g;
			auto placed = arrange(g, take(tree.update()), {208, 90}, h.fonts, std::move(prior));
			auto [receipt, done] = test::run(h.pool, std::move(g), placed);
			CHECK(receipt.batches == 1);
			return take(done.get());
		};
		auto first = solve({});
		CHECK(first->hit({99, 89}) == (Action{42, 4}));
		y.set(30);
		auto moved = solve(first);
		CHECK(moved->children.front()->children[0] == first->children.front()->children[2]);
		CHECK(moved->hit({80, 89}) == (Action{41, 6}));
		CHECK(moved->hit({99, 89}) == (Action{42, 6}));
		CHECK(moved->hit({199, 89}) == (Action{42, 7}));
	}

	TEST_CASE("resizing a grid retains the card program and refits its trailing overlay on the cell lane")
	{
		struct Card : View
		{
			unsigned id;
			bool operator==(Card const&) const = default;
			auto body() const
			{
				return Rectangle{}.fill({0xff202020}).overlay(Alignment::bottomTrailing)
				{
					Rectangle{}.fill({0xff008800}).frame({.width = 10, .height = 8}).wrap(Handler{{42, id}});
				};
			}
		};
		struct Grid : View
		{
			Observable<double> width;
			Collection<unsigned> rows;
			Scroll scroll;
			auto body() const
			{
				return LazyVGrid(
					GridLayout{{width(), 90}, {100, 30}}, scroll, rows, [](unsigned id) { return id; },
					[](unsigned id) { return Card{.id = id}; });
			}
		};
		Harness h;
		auto rows = std::make_shared<std::vector<unsigned>>();
		for (unsigned id = 0; id < 32; ++id) rows->push_back(id);
		Observable width(208.);
		auto tree = Grid{.width = width, .rows = rows, .scroll = {}}.mount();
		auto solve = [&](Layout prior)
		{
			Graph graph;
			auto placed = arrange(graph, take(tree.update()), {width(), 90}, h.fonts, std::move(prior));
			auto [receipt, done] = test::run(h.pool, std::move(graph), placed);
			CHECK(receipt.batches == 1);
			return take(done.get());
		};
		auto first = solve({});
		CHECK(first->hit({99, 89}) == (Action{42, 4}));
		width.set(248.);
		auto wide = solve(first);
		auto cells = [](Layout node) -> std::vector<Layout> const&
		{
			while (node->children.size() == 1) node = node->children.front();
			REQUIRE((*node->program->body)[0].op.get<ir::Matrix>());
			return node->children;
		};
		auto& before = cells(first);
		auto& after = cells(wide);
		REQUIRE(before.size() == 6);
		REQUIRE(before.size() == after.size());
		for (std::size_t i = 0; i < before.size(); ++i) CHECK(before[i]->program == after[i]->program);
		CHECK_FALSE(wide->hit({99, 89}));
		CHECK(wide->hit({119, 89}) == (Action{42, 4}));
		CHECK(wide->hit({239, 89}) == (Action{42, 5}));
	}

	TEST_CASE("styled grid track clicks centre the thumb and hand off to continuous drag")
	{
		Harness h;
		int runs = 0;
		auto data = std::make_shared<std::vector<Item>>();
		for (unsigned i = 0; i < 100; ++i) data->push_back({i, &runs});
		Scroll scroll;
		GridLayout grid{.viewport = {106, 80},
			.minimum_cell = {100, 20},
			.track = 6,
			.indicator = {.minimumLength = 12, .rounded = false, .jumpToClick = true}};
		auto tree = LazyVGrid(grid, scroll, Collection<Item>(data), &Item::id, [](auto item) { return Cell(item); })
		                .layoutScale(1.5)
		                .mount();
		auto top = h.solve(tree);
		Point mid{155, 60};
		auto hit = top->pick(mid);
		REQUIRE(hit.control);
		REQUIRE(hit.scroll);
		CHECK(hit.control->target.handler.role == Role::thumb);
		CHECK(hit.scroll->thumb.height == 18);
		REQUIRE(scroll.grab(*hit.scroll, mid));
		CHECK(scroll() == hit.scroll->maximum * .5);
		scroll.move(*hit.scroll, {40, 120});
		CHECK(scroll() == hit.scroll->maximum);
		scroll.release();
		scroll.move(*hit.scroll, {40, 0});
		CHECK(scroll() == hit.scroll->maximum);
	}

	TEST_CASE("fractional detents keep velocity, a captured thumb stays direct and release ends capture")
	{
		using namespace std::chrono_literals;
		Observable offset(0.);
		Scroll gesture(offset);
		auto now = Scroll::Time{};
		for (int i = 0; i < 8; ++i)
		{
			gesture.wheel(.125, 300., now);
			for (int n = 0; n < 6; ++n)
			{
				double before = offset();
				now += 16ms;
				gesture.tick(now);
				CHECK(offset() > before);
			}
		}
		gesture.tick(now + 1s);
		CHECK(offset() == doctest::Approx(60.));
		CHECK_FALSE(gesture.moving());
		ScrollArea area{{0, 0, 100, 100}, {}, 60, 300, {100, 0, 10, 100}, {100, 15, 10, 25}, {1}, {}};
		REQUIRE(gesture.grab(area, {102, 20}));
		gesture.move(area, {50, 100});
		CHECK(offset() == 300.);
		gesture.release();
		gesture.move(area, {60, 12});
		CHECK(offset() == 300.);
		gesture.pixels(-3., 300.);
		CHECK(offset() == 297.);
	}

	TEST_CASE("optional listeners cannot shift an adjacent action into an old interaction slot")
	{
		struct Bar : View
		{
			Observable<bool> enabled;
			int* presses;
			auto body() const
			{
				return HStack({.spacing = 0})
				{
					Rectangle{}
						.fill({0xffffffff})
						.frame({.width = 30, .height = 20})
						.gesture(DragGesture{}, {.isEnabled = enabled()})
						.help(enabled() ? "Move" : "");
					Button([counter = presses] { ++*counter; })
					{
						Rectangle{}.fill({0xffffffff}).frame({.width = 30, .height = 20});
					};
				};
			}
		};
		Observable enabled(true);
		int presses = 0;
		auto tree = Bar{.enabled = enabled, .presses = &presses}.mount();
		Harness h;
		auto initial = h.solve(tree);
		auto drag = initial->pick({5, 5}).control;
		auto button = initial->pick({40, 5}).control;
		REQUIRE(drag);
		REQUIRE(button);
		enabled.set(false);
		auto pinned = h.solve(tree, initial);
		CHECK_FALSE(pinned->pick({5, 5}).control);
		CHECK_FALSE(tree.activate(drag->target.handler.action));
		REQUIRE(tree.activate(button->target.handler.action));
		CHECK(presses == 1);
		enabled.set(true);
		auto restored = h.solve(tree, pinned);
		auto fresh = restored->pick({5, 5}).control;
		REQUIRE(fresh);
		CHECK_FALSE(fresh->target.handler.action == drag->target.handler.action);
	}

	TEST_CASE("picker selection follows typed tags, independently of keyed and conditional mount sites")
	{
		struct Marker
		{
			auto body(Text, bool selected, ButtonState) const
			{
				return Rectangle{}.fill({0xffffffff}).frame({.width = selected ? 80. : 40., .height = 20});
			}
		};
		struct Panel : View
		{
			Observable<int> choice;
			Observable<bool> extra;
			Observable<std::vector<int>> order;
			Observable<int> confirmed;
			int* request;
			int* builds;
			auto body() const
			{
				++*builds;
				return VStack({.spacing = 0, .alignment = HorizontalAlignment::leading})
				{
					Picker(choice.binding())
					{
						if (extra())
						{
							Text("First").tag(0);
						}
						ForEach(order(), [](int i) { return i + 10; }, [](int i) { return Text("Choice").tag(i); });
					}
					.pickerStyle(Marker{});
					Picker(confirmed.project(), [value = request](int n) { *value = n; })
					{
						Text("Saved").tag(9);
					}
					.pickerStyle(Marker{});
				};
			}
		};
		Harness h;
		Observable choice(1);
		Observable extra(false);
		Observable order(std::vector<int>{1, 2});
		Observable confirmed(0);
		int request = 0, builds = 0;
		auto tree = Panel{.choice = choice,
			.extra = extra,
			.order = order,
			.confirmed = confirmed,
			.request = &request,
			.builds = &builds}
		                .mount();
		auto first = h.solve(tree);
		auto second = first->pick({10, 30}).control;
		auto saved = first->pick({10, 50}).control;
		REQUIRE(second);
		REQUIRE(saved);
		CHECK(second->visible.width == 40);
		REQUIRE(tree.activate(second->target.handler.action));
		REQUIRE(tree.activate(saved->target.handler.action));
		CHECK(choice() == 2);
		CHECK(request == 9);
		CHECK(confirmed() == 0);
		auto changed = h.solve(tree, first);
		CHECK(builds == 1);
		CHECK(changed->pick({70, 30}).control.has_value());
		CHECK_FALSE(changed->pick({70, 50}).control.has_value());
		confirmed.set(9);
		order.set({2, 1});
		extra.set(true);
		auto moved = h.solve(tree, changed);
		auto same = moved->pick({70, 30}).control;
		REQUIRE(same);
		CHECK(same->target == second->target);
		CHECK(moved->pick({70, 70}).control.has_value());
	}

	TEST_CASE("flexible stacks and columns retain negotiated metrics for ink but not sibling size changes")
	{
		struct Cell : View
		{
			Observable<Color> color;
			auto body() const
			{
				return Rectangle{}.fill(color()).height(20);
			}
		};
		struct Fixed : View
		{
			Observable<double> width;
			auto body() const
			{
				return Rectangle{}.fill({0xffffffff}).frame({.width = width(), .height = 20});
			}
		};
		struct Row : View
		{
			Cell cell;
			Fixed fixed;
			auto body() const
			{
				HStack({.spacing = 0})
				{
					cell.flexible();
					fixed;
				};
			}
		};
		struct Table : View
		{
			Cell cell;
			Fixed fixed;
			auto body() const
			{
				Grid({.flexibleColumn = 0})
				{
					GridRow()
					{
						cell;
						fixed;
					};
				};
			}
		};
		Harness h;
		auto exercise = [&]<class Container>()
		{
			Observable color(Color{0xffff0000});
			Observable width(40.);
			auto tree = Container{.cell = Cell{.color = color}, .fixed = Fixed{.width = width}}.mount();
			auto first = h.solve(tree);
			color.set({0xff00ff00});
			auto ink = h.solve(tree, first);
			CHECK(ink->ink != first->ink);
			CHECK(ink->metrics == first->metrics);
			CHECK(ink->routes == first->routes);
			width.set(80);
			auto changed = h.solve(tree, ink);
			auto fresh = h.solve(tree);
			CHECK(changed->metrics != ink->metrics);
			CHECK(changed->children.at(0)->size.width < ink->children.at(0)->size.width);
			CHECK(changed->children.at(0)->size == fresh->children.at(0)->size);
			REQUIRE(changed->metrics->boxes.size() == fresh->metrics->boxes.size());
			for (std::size_t i = 0; i < changed->metrics->boxes.size(); ++i)
			{
				CHECK(changed->metrics->boxes[i].size == fresh->metrics->boxes[i].size);
				CHECK(changed->metrics->boxes[i].offset == fresh->metrics->boxes[i].offset);
			}
		};
		exercise.operator()<Row>();
		exercise.operator()<Table>();
	}

} // namespace
