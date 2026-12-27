#include <algorithm>
#include <cstdint>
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
	using retinue::paint::Buffer;
	using retinue::paint::Damage;
	using retinue::paint::Extent;
	using test::take;

	constexpr Extent pixels{160, 120};
	constexpr auto attach = [](Buffer const&, Damage const&) noexcept
	{
		return true;
	};

	Buffer fresh()
	{
		return take(Buffer::allocate(pixels));
	}

	auto request(Executor& pool, Surface& surface, ViewTree& root, Buffer buffer)
	{
		Graph graph;
		auto target = take(surface.draw(graph, std::move(buffer), take(root.update()), {128, 96}));
		return test::run(pool, std::move(graph), target).second;
	}

	struct Tile : View
	{
		Observable<Color> fill;
		Observable<unsigned> id;
		Tile(Observable<Color> fill, Observable<unsigned> id) : fill(fill), id(id) {}
		bool operator==(Tile const&) const = default;
		auto body() const
		{
			return Rectangle{}.fill(fill()).frame({.width = 32, .height = 24}).wrap(Handler{{1, id()}});
		}
	};

	TEST_CASE("only a successful current surface commit replaces pixels and routes together")
	{
		Executor pool(2);
		Surface surface(pixels, 1.25);
		Observable fill(Color{0xffff0000});
		Observable id(1u);
		auto root = Tile(fill, id).mount();
		auto first = take(request(pool, surface, root, fresh()).get());
		CHECK_FALSE(surface.accepted());
		REQUIRE(surface.present(first, attach));
		REQUIRE(surface.accepted());
		auto hit = [&]
		{
			return surface.accepted()->hit({8, 10});
		};
		CHECK(hit() == (Action{1, 1}));
		id.set(2u);
		auto second = take(request(pool, surface, root, std::move(first).release()).get());
		CHECK(hit() == (Action{1, 1}));
		bool no_damage = false;
		REQUIRE(surface.present(second,
			[&](Buffer const&, Damage const& changes) noexcept
			{
				no_damage = changes.empty();
				return true;
			}));
		CHECK(no_damage);
		CHECK(hit() == (Action{1, 2}));

		id.set(3u);
		fill.set({0xff00ff00});
		auto stale = request(pool, surface, root, std::move(second).release());
		id.set(4u);
		auto next = take(request(pool, surface, root, fresh()).get());
		auto old = take(stale.get());
		CHECK_FALSE(surface.present(old, attach));
		CHECK_FALSE(surface.present(next, [](Buffer const&, Damage const&) noexcept { return false; }));
		CHECK(hit() == (Action{1, 2}));
		auto retry = take(request(pool, surface, root, std::move(old).release()).get());
		std::int64_t damage = 0;
		REQUIRE(surface.present(retry,
			[&](Buffer const&, Damage const& changes) noexcept
			{
				for (auto r : changes.boxes()) damage += (r.x2 - r.x1) * (r.y2 - r.y1);
				return true;
			}));
		CHECK(damage == 40 * 30);
		CHECK(retry.buffer().pixels()[0] == 0xff00ff00);
		CHECK(hit() == (Action{1, 4}));
		auto late = request(pool, surface, root, std::move(retry).release());
		surface.revoke();
		auto completed = take(late.get());
		CHECK_FALSE(surface.present(completed, attach));
		CHECK_FALSE(surface.accepted());
	}

	TEST_CASE("late isolated image demands join even with one worker and survive a closed window")
	{
		struct pair : View
		{
			Observable<Color> color;
			Observable<unsigned> id;
			pair(Observable<Color> color, Observable<unsigned> id) : color(color), id(id) {}
			bool operator==(pair const&) const = default;
			auto body() const
			{
				return HStack()
				{
					Tile(color, id).opacity(.5);
					Tile(color, id).opacity(.25);
				};
			}
		};
		for (unsigned n : {1, 3})
		{
			Executor pool(n);
			auto future = [&]
			{
				Surface surface(pixels, 1.25);
				auto root = pair(Observable(Color{0xffffffff}), Observable(5u)).mount();
				return request(pool, surface, root, fresh());
			}();
			auto ready = take(future.get());
			CHECK((ready.buffer().pixels()[8] >> 24) == 128);
			CHECK((ready.buffer().pixels()[48] >> 24) == 64);
		}
	}

	TEST_CASE("fractional scroll, row crossings and exposed edges repair exactly on rotating buffers")
	{
		struct card : View
		{
			unsigned id;
			card(unsigned id) : id(id) {}
			bool operator==(card const&) const = default;
			auto body() const
			{
				return RoundedRectangle{.cornerRadius = 3}.fill({0x80000000u | (id * 0x1122u)}).wrap(Handler{{1, id}});
			}
		};
		auto items = std::make_shared<std::vector<unsigned>>();
		for (unsigned i = 0; i < 100; ++i) items->push_back(i);
		Observable scroll(0.);
		auto root = LazyVGrid(
			GridLayout{{128, 96}, {38, 25}, {2, 3}, {2, 3, 4, 2}}, scroll, Collection<unsigned>(items),
			[](unsigned n) { return n; },
			[](auto entry)
			{
				return card(entry);
			}).mount();
		Surface surface(pixels, 1.25);
		Executor pool(3);
		Buffer buffers[]{fresh(), fresh(), fresh()};
		int step = 0;
		for (double y : {0., 3.5, 29., 30., 60.5, 145., 1400., 0.})
		{
			scroll.set(y);
			auto& buffer = buffers[step++ % 3];
			auto frame = take(request(pool, surface, root, std::move(buffer)).get());
			Surface reference(pixels, 1.25);
			auto full = take(request(pool, reference, root, fresh()).get());
			CAPTURE(y);
			CHECK(std::ranges::equal(frame.buffer().pixels(), full.buffer().pixels()));
			REQUIRE(surface.present(frame, attach));
			buffer = std::move(frame).release();
		}
	}

	TEST_CASE("viewport contact shadows follow hidden content, not the moving child or scrollbar")
	{
		struct Page : View
		{
			Scroll scroll;
			auto body() const
			{
				return ScrollView({.limit = {128, 96},
									  .track = 8,
									  .thumb = {},
									  .indicator = {.topShadow = {0x30000006}, .bottomShadow = {0x30000006}}},
					scroll)
				{
					Rectangle{}.fill({0xffffffff}).frame({.width = 120, .height = 192});
				};
			}
		};
		Observable position(0.);
		auto tree = Page{.scroll = position}.mount();
		Surface surface(pixels, 1.25);
		Executor pool(2);
		auto target = fresh();
		for (double y : {0., 15., 500., 0.})
		{
			CAPTURE(y);
			position.set(y);
			auto frame = take(request(pool, surface, tree, std::move(target)).get());
			auto sample = [&](int row, int column = 2)
			{
				return frame.buffer().pixels()[row * 160 + column];
			};
			for (bool bottom : {false, true})
			{
				auto ink = [&](int i)
				{
					return (sample(bottom ? 119 - i : i) >> 16) & 255;
				};
				if (bottom ? y < 120 : y > 0)
				{
					CHECK(ink(0) < ink(1));
					CHECK(ink(1) < ink(3));
					CHECK(ink(3) < 255);
					CHECK(sample(bottom ? 119 : 0) == sample(bottom ? 119 : 0, 145));
				}
				else CHECK(ink(0) == 255);
				CHECK(ink(5) == 255);
			}
			CHECK(sample(0, 155) == 0);
			CHECK(sample(119, 155) == 0);
			REQUIRE(surface.present(frame, attach));
			target = std::move(frame).release();
		}
	}

} // namespace
