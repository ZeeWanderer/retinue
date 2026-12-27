#include <chrono>
#include <latch>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>
#include <doctest/doctest.h>

import retinue.test;
import retinue.pump;
import retinue.operation;

namespace
{

	using namespace std::chrono_literals;
	using namespace retinue;
	using namespace retinue::session;
	using test::take;

	constexpr paint::Extent extent{60, 60};
	constexpr auto commit = [](auto&, auto&, ui::Placed const&) noexcept
	{
		return true;
	};
	struct Badge : ui::View
	{
		ui::Observable<unsigned> value;
		Badge(ui::Observable<unsigned> value) : value(value) {}
		bool operator==(Badge const&) const = default;
		auto body() const
		{
			return ui::Rectangle{}.fill({0xff004400}).wrap(ui::Handler{{1, value()}});
		}
	};

	void await(Pump& pump)
	{
		Poll poll;
		auto notice = poll.add(pump.fd());
		REQUIRE(poll.wait(Poll::Clock::now() + 2s));
		REQUIRE(poll.readable(notice));
	}

	TEST_CASE("a reset operation cannot deliver a retired generation into its successor")
	{
		std::latch entered{1}, resume{1};
		compute::Executor pool(1);
		Operation<int> operation;
		compute::Graph first;
		auto slow = first.blocking(
			[&](std::stop_token)
			{
				entered.count_down();
				resume.wait();
				return 1;
			});
		REQUIRE(operation.start(pool, std::move(first), slow));
		entered.wait();
		operation.reset();
		compute::Graph second;
		auto current = second.produce([](compute::Team&) { return 2; });
		auto started = operation.start(pool, std::move(second), current);
		resume.count_down();
		REQUIRE(started);
		Poll poll;
		operation.watch(poll);
		REQUIRE(poll.wait(Poll::Clock::now() + 2s));
		auto value = operation.take();
		REQUIRE(value);
		REQUIRE(*value);
		CHECK(**value == 2);
		CHECK_FALSE(operation.busy());
	}

	TEST_CASE("a display admits only one draw, coalesces later intent and wakes without waiting on the owner")
	{
		compute::Executor pool(1);
		auto pump = take(Pump::open(pool, extent));
		ui::Observable id(1u);
		auto root = Badge(id).mount();
		auto request = [&]
		{
			pump->request({take(root.update()), {60, 60}, {}});
		};
		CHECK_FALSE(take(pump->finish(commit)));
		request();
		REQUIRE(pump->start(take(paint::Buffer::allocate(extent)), {}));
		for (unsigned n : {2, 3, 4})
		{
			id.set(n);
			request();
		}
		CHECK(pump->busy());
		CHECK(pump->wanted());
		CHECK_FALSE(pump->input().accepted());
		await(*pump);
		auto first = take(pump->finish(commit));
		REQUIRE(first);
		CHECK(first->attached);
		CHECK(pump->input().accepted()->hit({5, 5}) == (ui::Action{1, 1}));
		CHECK_FALSE(pump->busy());
		REQUIRE(pump->start(std::move(first->buffer), {}));
		await(*pump);
		auto rejected = take(pump->finish([](auto&, auto&, ui::Placed const&) noexcept { return false; }));
		REQUIRE(rejected);
		CHECK_FALSE(rejected->attached);
		CHECK(pump->wanted());
		CHECK(pump->input().accepted()->hit({5, 5}) == (ui::Action{1, 1}));
		REQUIRE(pump->start(std::move(rejected->buffer), {}));
		await(*pump);
		auto last = take(pump->finish(commit));
		REQUIRE(last);
		CHECK(last->attached);
		CHECK_FALSE(pump->wanted());
		CHECK(pump->input().accepted()->hit({5, 5}) == (ui::Action{1, 4}));
	}

	TEST_CASE("resize retains accepted input through rejection and invalidates the entire new backing")
	{
		compute::Executor pool(2);
		auto pump = take(Pump::open(pool, extent));
		ui::Observable id(1u);
		auto root = Badge(id).mount();
		pump->request({take(root.update()), {60, 60}, {}});
		REQUIRE(pump->start(take(paint::Buffer::allocate(extent)), {}));
		constexpr paint::Extent next{73, 42};
		CHECK_FALSE(pump->resize(next, 1));
		await(*pump);
		REQUIRE(take(pump->finish(commit))->attached);
		auto old = pump->input().accepted();
		REQUIRE(old);
		REQUIRE(pump->resize(next, 1));
		CHECK(pump->input().accepted() == old);
		id.set(2);
		pump->request({take(root.update()), {73, 42}, {}});
		REQUIRE(pump->start(take(paint::Buffer::allocate(next)), {}));
		await(*pump);
		auto rejected = take(pump->finish([](auto&, auto&, ui::Placed const&) noexcept { return false; }));
		REQUIRE(rejected);
		CHECK_FALSE(rejected->attached);
		CHECK(pump->input().accepted() == old);
		REQUIRE(pump->start(std::move(rejected->buffer), {}));
		await(*pump);
		auto result = take(pump->finish(
			[](auto&, auto& damage, ui::Placed const&) noexcept
			{
				auto boxes = damage.boxes();
				return boxes.size() == 1 && !boxes[0].x1 && !boxes[0].y1 && boxes[0].x2 == 73 && boxes[0].y2 == 42;
			}));
		REQUIRE(result);
		CHECK(result->attached);
		CHECK(pump->input().accepted()->hit({68, 5}) == (ui::Action{1, 2}));
		CHECK_FALSE(pump->input().accepted()->hit({5, 48}));
	}

	TEST_CASE("closing admission cannot publish a revoked or orphaned frame")
	{
		compute::Executor pool(2);
		for (int i = 0; i < 8; ++i)
		{
			auto pump = take(Pump::open(pool, extent));
			auto root = Badge(ui::Observable(2u)).mount();
			pump->request({take(root.update()), {60, 60}, {}});
			REQUIRE(pump->start(take(paint::Buffer::allocate(extent)), {}));
			if (i % 2) continue;
			pump->revoke();
			await(*pump);
			bool published = false;
			auto result = pump->finish([&](auto&, auto&, ui::Placed const&) noexcept { return published = true; });
			if (result) REQUIRE(result->has_value());
			else CHECK(result.error().code == Errc::cancelled);
			CHECK_FALSE(published);
			CHECK_FALSE(pump->wanted());
			CHECK_FALSE(pump->input().accepted());
		}
	}

} // namespace
