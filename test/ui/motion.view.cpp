#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.surface;

namespace
{

	using namespace retinue::ui;
	using namespace retinue::compute;
	using namespace std::chrono_literals;
	using test::take;

	constexpr Animation linear{100ms, Curve::linear};

	TEST_CASE("mount transitions are implicit by default and compare by resolved value")
	{
		static_assert(sizeof(ir::Mount) < sizeof(Transition));
		ir::Mount plain{3, 2};
		plain.set_transition({});
		ir::resolve(plain, 2);
		CHECK_FALSE(plain.custom);
		CHECK(plain.transition() == Transition{});
		CHECK(ir::changed(plain, ir::Mount{3, 1}) == ir::uses<ir::Mount>());

		Transition effect{.insertion = {.offset = {4, -2}}, .removal = {.offset = {-8, 6}, .fade = false}};
		auto authored = plain;
		authored.set_transition(effect);
		CHECK(ir::changed(plain, authored) == ir::behavior);
		auto scaled = authored;
		CHECK(scaled.custom == authored.custom);
		ir::resolve(scaled, 1.5);
		CHECK(authored.transition() == effect);
		CHECK(scaled != authored);
		auto equivalent = plain;
		equivalent.set_transition({.insertion = {.offset = {6, -3}}, .removal = {.offset = {-12, 9}, .fade = false}});
		CHECK(scaled == equivalent);
		CHECK(ir::changed(scaled, equivalent) == 0);
		scaled.set_transition({});
		CHECK_FALSE(scaled.custom);
		CHECK(scaled == plain);
	}

	struct Player
	{
		Executor pool{3};
		Surface surface{{100, 80}};
		ViewTree root;

		explicit Player(ViewTree root) : root(std::move(root)) {}

		Frame at(std::chrono::milliseconds time, std::optional<Animation> animation = {}, bool reduced = false,
			bool commit = true)
		{
			Graph graph;
			auto product = take(surface.draw(graph, take(retinue::paint::Buffer::allocate({100, 80})),
				take(root.update(Time{} + time, reduced)), {100, 80}, {}, {Time{} + time, animation, reduced}));
			auto frame = take(test::run(pool, std::move(graph), product).second.get());
			bool accepted = surface.present(frame, [&](auto&, auto&) noexcept { return commit; });
			REQUIRE(accepted == commit);
			return frame;
		}
	};

	struct Card : View
	{
		unsigned id;
		Card(unsigned id) : id(id) {}
		bool operator==(Card const&) const = default;
		auto body() const
		{
			return Rectangle{}.fill({0xffff0000}).frame({.width = 48, .height = 20}).wrap(Handler{{1, id}});
		}
	};

	TEST_CASE("insertion and removal belong to the entering and departing view respectively")
	{
		struct Page : View
		{
			Observable<bool> show;
			auto body() const
			{
				return VStack()
				{
					Group()
					{
						if (show())
						{
							Card(1u);
						}
					}
					.transition({.insertion = {.offset = {12, 0}}, .removal = {.offset = {-12, 0}, .fade = !show()}});
				}
				.frame({.width = 48, .height = 20, .alignment = Alignment::topLeading});
			}
		};
		Observable show(false);
		Player player(Page{.show = show}.mount());
		player.at(0ms);
		show.set(true);
		player.at(10ms, linear);
		auto entering = player.at(60ms);
		CHECK(entering.buffer().pixels()[2] == 0);
		CHECK((entering.buffer().pixels()[10] >> 24) == 128);
		player.at(110ms);
		show.set(false);
		player.at(120ms, linear);
		auto leaving = player.at(170ms);
		CHECK(leaving.buffer().pixels()[41] == 0xffff0000);
		CHECK(leaving.buffer().pixels()[43] == 0);
		CHECK_FALSE(player.surface.accepted()->hit({10, 1}));
		player.at(220ms);
		CHECK_FALSE(player.surface.moving());
	}

	TEST_CASE("removal releases capture immediately; reversal resumes partial ink but not the old action lifetime")
	{
		struct panel : View
		{
			Observable<bool> show;
			int* builds;
			panel(Observable<bool> show, int* builds) : show(show), builds(builds) {}
			bool operator==(panel const&) const = default;
			auto body() const
			{
				++*builds;
				return VStack()
				{
					Card(1u);
					Group()
					{
						if (show())
						{
							Card(2u);
						}
					}
					.transition({.insertion = {.offset = {8, 0}}});
				}
				.clipped();
			}
		};
		Observable show(true);
		int builds = 0;
		Player player(panel(show, &builds).mount());
		player.at(0ms);
		auto& surface = player.surface;
		auto& in
		= surface.input();
		in
		.press({20, 25});
		REQUIRE(in.captured().control);
		auto key = in
		.captured().control->target;
		show.set(false);
		player.at(10ms, linear);
		REQUIRE(surface.moving());
		CHECK_FALSE(in.captured().control);
		CHECK_FALSE(surface.accepted()->hit({20, 25}));
		auto middle = player.at(60ms);
		CHECK(surface.accepted()->size.height == 30);
		auto pixel = middle.buffer().pixels()[2520];
		CHECK((pixel >> 24) == 128);
		CHECK(middle.buffer().pixels()[2502] == 0);
		CHECK(middle.buffer().pixels()[3520] == 0);
		CHECK(builds == 2);
		player.at(80ms, {}, false, false);
		CHECK(surface.accepted()->size.height == 30);
		show.set(true);
		auto reversal = player.at(85ms, linear);
		CHECK(reversal.buffer().pixels()[2520] == pixel);
		CHECK(surface.accepted()->size.height == 30);
		REQUIRE(in.hover().control);
		CHECK(in.hover().control->target != key);
		CHECK_FALSE(in.release({20, 25}));
		player.at(135ms);
		CHECK(surface.accepted()->size.height == 35);
		player.at(185ms);
		CHECK_FALSE(surface.moving());
		CHECK_FALSE(surface.accepted()->effects);
		CHECK(surface.accepted()->size.height == 40);
		CHECK(builds == 3);
	}

	TEST_CASE("a vertical reveal crops ink and hits together without clipping an overhanging side rail")
	{
		struct panel : View
		{
			Observable<bool> show;
			auto body() const
			{
				return VStack()
				{
					Card(1u);
					if (show())
					{
						Card(2u);
					}
				}
				.frame({.width = 25, .alignment = Alignment::topLeading}).clipped(Edge::vertical);
			}
		};
		Observable show(false);
		Player player(panel{.show = show}.mount());
		player.at(0ms);
		show.set(true);
		player.at(10ms, linear);
		auto frame = player.at(60ms);
		CHECK(player.surface.accepted()->size.height == 30);
		CHECK((frame.buffer().pixels()[2540] >> 24) != 0);
		CHECK(player.surface.accepted()->hit({40, 25}));
		CHECK(frame.buffer().pixels()[3540] == 0);
		CHECK_FALSE(player.surface.accepted()->hit({40, 35}));
	}

	TEST_CASE("keyed movement uses the visible slot coordinates and reduced motion finishes immediately")
	{
		struct rows : View
		{
			Observable<std::vector<unsigned>> values;
			rows(Observable<std::vector<unsigned>> values) : values(values) {}
			bool operator==(rows const&) const = default;
			auto body() const
			{
				return VStack()
				{
					ForEach(values(), [](unsigned id) { return id; }, [](auto entry) { return Card(entry); });
				};
			}
		};
		Observable order(std::vector{1u, 2u, 3u});
		Player player(rows(order).mount());
		player.at(0ms);
		auto& surface = player.surface;
		auto before = surface.accepted()->children[0];
		order.set({2, 3, 1});
		player.at(10ms, linear);
		CHECK(surface.accepted()->hit({4, 1}) == (Action{1, 1}));
		player.at(35ms);
		CHECK(surface.accepted()->hit({4, 12}) == (Action{1, 1}));
		CHECK(surface.accepted()->children[2] == before);
		player.at(50ms, {}, true);
		CHECK_FALSE(surface.moving());
		CHECK(surface.accepted()->hit({4, 12}) == (Action{1, 2}));
	}

	TEST_CASE("offset moves pixels and input together, including interruption and reduced motion")
	{
		struct page : View
		{
			Observable<double> x;
			auto body() const
			{
				return Card(1u).offset({x(), 0});
			}
		};
		Observable x(0.);
		Player player(page{.x = x}.mount());
		player.at(0ms);
		x.set(40.);
		player.at(10ms, linear);
		auto middle = player.at(60ms);
		CHECK(middle.buffer().pixels()[10] == 0);
		CHECK(middle.buffer().pixels()[25] == 0xffff0000);
		CHECK_FALSE(player.surface.accepted()->hit({10, 5}));
		CHECK(player.surface.accepted()->hit({25, 5}) == (Action{1, 1}));
		x.set(0.);
		auto reversed = player.at(60ms, linear);
		CHECK(reversed.buffer().pixels()[10] == 0);
		CHECK(reversed.buffer().pixels()[25] == 0xffff0000);
		player.at(110ms);
		CHECK_FALSE(player.surface.accepted()->hit({5, 5}));
		CHECK(player.surface.accepted()->hit({12, 5}) == (Action{1, 1}));
		player.at(120ms, {}, true);
		CHECK_FALSE(player.surface.moving());
		CHECK(player.surface.accepted()->hit({5, 5}) == (Action{1, 1}));
	}

	TEST_CASE("opacity samples neither rebind nor remeasure the destination on each tick")
	{
		struct page : View
		{
			Observable<double> opacity;
			page(Observable<double> opacity) : opacity(opacity) {}
			bool operator==(page const&) const = default;
			auto body() const
			{
				return Card(1u).opacity(opacity());
			}
		};
		Observable alpha(0.);
		Player player(page(alpha).mount());
		player.at(0ms);
		auto child = player.surface.accepted()->children[0];
		alpha.set(1.);
		player.at(1ms, linear);
		auto metrics = player.surface.accepted()->metrics;
		auto frame = player.at(51ms);
		CHECK((frame.buffer().pixels()[0] >> 24) == 128);
		CHECK(player.surface.accepted()->metrics == metrics);
		CHECK(player.surface.accepted()->children[0] == child);
		CHECK(player.surface.accepted()->hit({2, 2}) == (Action{1, 1}));
		player.at(101ms);
		CHECK_FALSE(player.surface.moving());
	}

	TEST_CASE("stationary parents preserve fixed opacity and only the active child's deadline on reuse")
	{
		struct Rows : View
		{
			Observable<double> alpha;
			Observable<unsigned> other;
			auto body() const
			{
				return VStack()
				{
					Card(other()).opacity(.5);
					Card(2u).opacity(alpha()).animation({40ms, Curve::linear}, alpha());
				};
			}
		};
		Observable alpha(0.);
		Observable other(1u);
		Player player(Rows{.alpha = alpha, .other = other}.mount());
		player.at(0ms);
		alpha.set(1.);
		player.at(10ms, linear);
		other.set(3u);
		auto mid = player.at(30ms);
		CHECK((mid.buffer().pixels()[0] >> 24) == 128);
		CHECK((mid.buffer().pixels()[2500] >> 24) == 128);
		CHECK(player.surface.accepted()->hit({2, 2}) == (Action{1, 3}));
		player.at(50ms);
		CHECK_FALSE(player.surface.moving());
	}

	TEST_CASE("authored animation follows its value, not unrelated writes or window requests")
	{
		struct Fades : View
		{
			Observable<double> slow, fast;
			auto body() const
			{
				return VStack()
				{
					Card(1).opacity(slow()).animation(linear, slow());
					Card(2).opacity(fast());
				};
			}
		};
		Observable slow(0.), fast(0.);
		Player player(Fades{.slow = slow, .fast = fast}.mount());
		player.at(0ms);
		slow.set(1.);
		fast.set(1.);
		player.at(10ms);
		auto mid = player.at(60ms);
		CHECK((mid.buffer().pixels()[0] >> 24) == 128);
		CHECK((mid.buffer().pixels()[2500] >> 24) == 255);
		fast.set(0.);
		auto unrelated = player.at(60ms);
		CHECK((unrelated.buffer().pixels()[2500] >> 24) == 0);
		CHECK((unrelated.buffer().pixels()[0] >> 24) == 128);
		player.at(110ms);
		CHECK_FALSE(player.surface.moving());
		withAnimation(linear, [&] { fast.set(1.); });
		player.at(120ms);
		auto explicit_mid = player.at(170ms);
		CHECK((explicit_mid.buffer().pixels()[2500] >> 24) == 128);
		player.at(220ms);
		fast.set(0.);
		player.at(230ms);
		CHECK_FALSE(player.surface.moving());
	}

	TEST_CASE("unrelated writes preserve the original motion curve and input geometry on every frame")
	{
		struct Form : View
		{
			Observable<bool> expanded, highlighted;
			auto body() const
			{
				return VStack()
				{
					Card(1u).offset({expanded() ? 48. : 0., 0}).animation({100ms, Curve::ease_in_out}, expanded());
					Card(2u).opacity(highlighted() ? 1. : 0.);
				}
				.frame({.width = 100, .height = 80, .alignment = Alignment::topLeading});
			}
		};
		Observable expanded(false), highlighted(false);
		Player player(Form{.expanded = expanded, .highlighted = highlighted}.mount());
		player.at(0ms);
		expanded.set(true);
		player.at(10ms);
		for (int step = 1; step <= 4; ++step)
		{
			highlighted.set(!highlighted());
			auto frame = player.at(10ms + step * 25ms);
			double x = 48 * Animation{100ms, Curve::ease_in_out}.progress(step * 25ms);
			auto& layout = player.surface.accepted();
			CHECK_FALSE(layout->hit({x - 1, 10}));
			CHECK(layout->hit({x + 1, 10}) == (Action{1, 1}));
			CHECK(frame.buffer().pixels()[1000 + int(x) - 2] == 0);
			CHECK(frame.buffer().pixels()[1000 + int(x) + 2] == 0xffff0000);
			CHECK((frame.buffer().pixels()[2500] != 0) == highlighted());
			CHECK(player.surface.moving() == (step < 4));
		}
	}

	TEST_CASE("animatable bodies sample layout inputs before reflow and retire on reversal or reduced motion")
	{
		struct Reflow : View
		{
			double width, height;
			auto animatableData()
			{
				return std::tie(width, height);
			}
			auto body() const
			{
				return Rectangle{}
				    .fill({0xffff0000})
				    .frame({.width = width, .height = height})
				    .wrap(Handler{{1, width >= 60 ? 1u : 2u}});
			}
		};
		struct Panel : View
		{
			Observable<bool> wide, visible;
			auto body() const
			{
				return Group()
				{
					if (visible())
					{
						Reflow{.width = wide() ? 80. : 20., .height = wide() ? 60. : 30.}.animation(linear, wide());
					}
				};
			}
		};
		Observable wide(false), visible(true);
		Player player(Panel{.wide = wide, .visible = visible}.mount());
		player.at(0ms);
		CHECK_FALSE(player.root.animating());
		wide.set(true);
		player.at(10ms);
		REQUIRE(player.root.animating());
		player.at(60ms);
		auto const& layout = player.surface.accepted();
		CHECK(layout->size == Size{50, 45});
		auto hit = layout->pick({49, 44}).control;
		REQUIRE(hit);
		CHECK(hit->target.handler.action.subject == 2);
		CHECK_FALSE(layout->pick({51, 44}).control);
		CHECK_FALSE(player.surface.moving());
		wide.set(false);
		player.at(60ms);
		CHECK(player.surface.accepted()->size == Size{50, 45});
		player.at(110ms);
		CHECK(player.surface.accepted()->size == Size{35, 37.5});
		player.at(160ms);
		CHECK(player.surface.accepted()->size == Size{20, 30});
		CHECK_FALSE(player.root.animating());
		wide.set(true);
		player.at(170ms, {}, true);
		CHECK(player.surface.accepted()->size == Size{80, 60});
		CHECK_FALSE(player.root.animating());
		wide.set(false);
		player.at(180ms);
		CHECK(player.root.animating());
		visible.set(false);
		player.at(190ms);
		CHECK_FALSE(player.root.animating());
	}

	TEST_CASE("an animated viewport clips, paints and routes against its sampled box, not its destination")
	{
		struct List : View
		{
			Observable<double> width;
			Collection<unsigned> items;
			Scroll scroll;
			auto body() const
			{
				auto grid = GridLayout{.viewport = {width(), 70}, .minimum_cell = {64, 20}, .track = 6};
				return LazyVGrid(
					grid, scroll, items, [](unsigned i) { return i; },
					[](unsigned i, Size cell)
					{
						return Rectangle{}
						    .fill({0xffff0000})
						    .frame({.width = cell.width, .height = cell.height})
						    .wrap(Handler{{1, i}});
					})
				    .animation(linear, width());
			}
		};
		Observable width(100.);
		auto items = std::make_shared<std::vector<unsigned> const>(std::initializer_list<unsigned>{1, 2, 3, 4, 5, 6});
		Player player(List{.width = width, .items = items, .scroll = {}}.mount());
		player.at(0ms);
		width.set(70.);
		player.at(10ms);
		auto mid = player.at(60ms);
		auto const& layout = player.surface.accepted();
		auto area = layout->scroll_at({72, 8});
		REQUIRE(area);
		CHECK(area->viewport.width == 79);
		CHECK(area->thumb.x == 79);
		CHECK(area->maximum == 50);
		CHECK(mid.buffer().pixels()[8 * 100 + 72] == 0xffff0000);
		CHECK(layout->pick({72, 8}).control.has_value());
		CHECK_FALSE(layout->scroll_at({86, 8}));
	}

	ViewTree previews(HoverState<unsigned> hover, std::vector<std::pair<unsigned, double>>& phases)
	{
		return HoverPreview(hover, linear, linear,
			[log = &phases](auto const& hit, double amount)
			{
				log->emplace_back(hit.value, amount);
				return Card(hit.value).reveal(amount).hoverContent(hit);
			})
		    .mount();
	}

	TEST_CASE("hover previews cross, reverse from their visible progress and retire without an idle clock")
	{
		HoverState<unsigned> hover;
		std::vector<std::pair<unsigned, double>> phases;
		auto tree = previews(hover, phases);
		auto at = [&](auto time)
		{
			phases.clear();
			take(tree.update(Time{} + time));
		};
		at(0ms);
		CHECK_FALSE(tree.deadline());
		auto a = HoverState<unsigned>::Active{1, {}, {1, 7}};
		auto b = HoverState<unsigned>::Active{2, {}, {1, 8}};
		hover.active.set(a);
		at(10ms);
		at(60ms);
		REQUIRE(phases.size() == 1);
		CHECK(phases.front().second == doctest::Approx(.5));
		hover.active.set(b);
		at(60ms);
		at(110ms);
		REQUIRE(phases.size() == 2);
		CHECK(phases[0].first == 1);
		CHECK(phases[0].second == doctest::Approx(.25));
		hover.active.set(a);
		at(110ms);
		REQUIRE(phases.size() == 2);
		CHECK(phases.back().first == 1);
		CHECK(phases.back().second == doctest::Approx(.25));
		at(210ms);
		REQUIRE(phases.size() == 1);
		CHECK(phases[0].first == 1);
		CHECK_FALSE(tree.deadline());
		hover.active.set({});
		at(220ms);
		at(320ms);
		CHECK(phases.empty());
		CHECK_FALSE(tree.deadline());
	}

	TEST_CASE("reduced motion settles hover previews on mount, handoff and interruption")
	{
		HoverState<unsigned> hover;
		auto a = HoverState<unsigned>::Active{1, {}, {1, 7}};
		auto b = HoverState<unsigned>::Active{2, {}, {1, 8}};
		hover.active.set(a);
		std::vector<std::pair<unsigned, double>> phases;
		auto tree = previews(hover, phases);
		auto at = [&](auto time, bool reduced)
		{
			phases.clear();
			take(tree.update(Time{} + time, reduced));
		};
		at(0ms, true);
		CHECK(phases == decltype(phases){{1, 1.}});
		CHECK_FALSE(tree.deadline());
		hover.active.set(b);
		at(1ms, true);
		CHECK(phases == decltype(phases){{2, 1.}});
		CHECK_FALSE(tree.deadline());
		at(2ms, false);
		CHECK_FALSE(tree.deadline());
		hover.active.set(a);
		at(3ms, false);
		REQUIRE(phases.size() == 2);
		REQUIRE(tree.deadline() > Time{} + 4ms);
		at(4ms, true);
		CHECK(phases == decltype(phases){{1, 1.}});
		CHECK_FALSE(tree.deadline());
		hover.active.set({});
		at(5ms, true);
		CHECK(phases.empty());
		CHECK_FALSE(tree.deadline());
	}

	TEST_CASE("decorative timelines hold their first frame and resume with their own delay and phase")
	{
		for (auto schedule : {AnimationSchedule{16ms}, AnimationSchedule{33ms, 500ms}})
		{
			double seconds = -1;
			auto tree = TimelineView(schedule,
				[value = &seconds](auto elapsed)
				{
					*value = elapsed.count();
					return Card(1).opacity(1 - *value);
				}).mount();
			auto still = take(tree.update(Time{}, true));
			CHECK(seconds == 0);
			CHECK_FALSE(tree.deadline());
			CHECK(take(tree.update(Time{} + 1s, true)) == still);
			auto start = Time{} + 2s;
			take(tree.update(start, false));
			auto origin = start + schedule.delay;
			CHECK(tree.deadline() == origin + schedule.interval);
			auto elapsed = 2 * schedule.interval + 1ms;
			take(tree.update(origin + elapsed, false));
			CHECK(seconds == doctest::Approx(std::chrono::duration<double>(elapsed).count()));
			CHECK(tree.deadline() == origin + 3 * schedule.interval);
			take(tree.update(origin + elapsed + 1ms, true));
			CHECK(seconds == 0);
			CHECK_FALSE(tree.deadline());
		}
	}

	TEST_CASE("changing motion policy preserves functional deadlines alongside a decorative clock")
	{
		struct Clocks : View
		{
			unsigned* labels;
			unsigned* intervals;
			auto body() const
			{
				return VStack()
				{
					TimelineView(AnimationSchedule{16ms}, [](auto) { return Card(1); });
					TimelineView(
						[calls = labels](TimelineContext& tick)
						{
							if (++*calls == 1) tick.next = tick.now + 30ms;
							return Card(2);
						});
					TimelineView(50ms,
						[calls = intervals](auto)
						{
							++*calls;
							return Card(3);
						});
				};
			}
		};
		unsigned labels{}, intervals{};
		auto tree = Clocks{.labels = &labels, .intervals = &intervals}.mount();
		take(tree.update(Time{}, true));
		CHECK(tree.deadline() == Time{} + 30ms);
		take(tree.update(Time{} + 1ms, false));
		CHECK(tree.deadline() == Time{} + 17ms);
		take(tree.update(Time{} + 2ms, true));
		CHECK(tree.deadline() == Time{} + 30ms);
		CHECK(labels == 1);
		CHECK(intervals == 1);
		take(tree.update(Time{} + 30ms, true));
		CHECK(labels == 2);
		CHECK(tree.deadline() == Time{} + 50ms);
		take(tree.update(Time{} + 50ms, true));
		CHECK(intervals == 2);
		CHECK(tree.deadline() == Time{} + 100ms);
	}

	TEST_CASE("adaptive timeline only wakes on requested deadlines")
	{
		unsigned frames = 0;
		auto view = TimelineView(
			[calls = &frames](TimelineContext& tick)
			{
				++*calls;
				if (*calls == 1) tick.next = tick.now + 10ms;
				if (*calls == 2) tick.next = tick.now + 60s;
				return Rectangle{}.fill({0xff00ff00}).width(*calls);
			}).mount();
		auto t = Time{};
		take(view.update(t));
		CHECK(view.deadline() == t + 10ms);
		take(view.update(t + 12ms));
		CHECK(view.deadline() == t + 12ms + 60s);
		take(view.update(t + 59s));
		CHECK(frames == 2);
		take(view.update(t + 61s));
		CHECK(frames == 3);
		CHECK_FALSE(view.deadline());
	}

	TEST_CASE("mounted timeline skips missed ticks, keeps its phase and ends on removal")
	{
		struct Loading : View
		{
			Observable<bool> active;
			unsigned* frames;
			auto body() const
			{
				return Group()
				{
					if (active())
					{
						TimelineView(50ms,
							[calls = frames](auto elapsed)
							{
								++*calls;
								return Rectangle{}.fill({0xff00ff00}).width(1 + elapsed.count());
							});
					}
				};
			}
		};
		Observable active(true);
		unsigned frames = 0;
		auto view = Loading{.active = active, .frames = &frames}.mount();
		auto t = Time{};
		auto initial = take(view.update(t));
		CHECK(view.deadline() == t + 50ms);
		CHECK(take(view.update(t + 20ms)) == initial);
		CHECK(frames == 1);
		CHECK(take(view.update(t + 125ms)) != initial);
		CHECK(view.deadline() == t + 150ms);
		CHECK(frames == 2);
		active.set(false);
		take(view.update(t + 150ms));
		CHECK_FALSE(view.deadline());
		CHECK(frames == 2);
		active.set(true);
		take(view.update(t + 310ms));
		CHECK(view.deadline() == t + 360ms);
	}

} // namespace
