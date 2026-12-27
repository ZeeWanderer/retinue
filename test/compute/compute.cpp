#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <latch>
#include <memory>
#include <stop_token>
#include <thread>
#include <utility>
#include <doctest/doctest.h>

import retinue.test;

using namespace retinue;
using namespace retinue::compute;

TEST_CASE("blocked I/O keeps the CPU team runnable and resumes on the originating executor")
{
	using namespace std::chrono_literals;
	std::latch entered{1}, resume{1};
	Executor pool(1, 1);
	Graph graph;
	auto seed = graph.produce([](Team&) { return std::this_thread::get_id(); });
	auto read = graph.blocking(
		[&](std::stop_token, std::thread::id cpu)
		{
			entered.count_down();
			resume.wait();
			return cpu != std::this_thread::get_id() ? 11 : 0;
		},
		seed);
	auto result = graph.produce([](Team&, int number, std::thread::id cpu)
		{ return cpu == std::this_thread::get_id() ? number : 0; }, read, seed);
	auto future = test::run(pool, std::move(graph), result).second;
	entered.wait();
	Graph other;
	auto independent = other.produce([](Team&) { return 7; });
	auto answer = test::run(pool, std::move(other), independent).second;
	auto ready = answer.wait_for(2s);
	resume.count_down();
	REQUIRE(ready == std::future_status::ready);
	CHECK(test::take(answer.get()) == 7);
	CHECK(test::take(future.get()) == 11);
}

TEST_CASE("immediate blocking completions release each dependent exactly once")
{
	for (unsigned width : {1, 4})
	{
		Executor pool(width, 3);
		for (unsigned pass = 0; pass < 32; ++pass)
		{
			Graph graph;
			auto value = graph.input(0);
			for (int i = 0; i < 32; ++i) value = graph.blocking([](std::stop_token, int n) { return n + 1; }, value);
			REQUIRE(test::take(test::run(pool, std::move(graph), value).second.get()) == 32);
		}
	}
}

TEST_CASE("outstanding external inputs leave a single worker available")
{
	Executor pool(1);
	Graph graph;
	auto ignored = graph.external<int>([](Completion<int>, std::stop_token) { std::abort(); });
	(void)ignored;
	std::promise<Completion<int>> token;
	auto started = token.get_future();
	auto seed = graph.produce([](Team&) { return 3; });
	auto slow = graph.external<int>(
		[&](Completion<int> done, std::stop_token, int n)
		{
			if (n == 3) token.set_value(std::move(done));
		},
		seed);
	auto fast = graph.external<int>([](Completion<int> done, std::stop_token) { done(2); });
	auto sum = graph.produce([](Team&, int a, int b) { return a + b; }, slow, fast);
	auto [receipt, answer] = test::run(pool, std::move(graph), sum);
	REQUIRE(started.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
	auto finish = started.get();
	Graph other;
	auto value = other.produce([](Team&) { return 17; });
	auto independent = test::run(pool, std::move(other), value).second;
	REQUIRE(independent.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
	CHECK(test::take(independent.get()) == 17);
	CHECK(answer.wait_for(std::chrono::seconds(0)) != std::future_status::ready);
	finish(40);
	finish(0);
	CHECK(test::take(answer.get()) == 42);
}

TEST_CASE("external failure and abandonment drain the graph without consuming missing values")
{
	for (unsigned width : {1, 3})
	{
		Executor pool(width);
		for (int i = 0; i < 100; ++i)
		{
			Graph graph;
			auto missing = graph.external<int>(
				[i](Completion<int> done, std::stop_token)
				{
					if (i % 2) done(fail(Errc::io, "read"));
				});
			auto later = graph.external<int>([](Completion<int>, std::stop_token, int) { std::abort(); }, missing);
			auto value = test::run(pool, std::move(graph), later).second.get();
			REQUIRE_FALSE(value);
			CHECK(value.error().code == (i % 2 ? Errc::io : Errc::cancelled));
		}
	}
}

TEST_CASE("cancellation during a retained external call still drains its release")
{
	Executor pool(1);
	Graph graph;
	std::promise<Completion<int>> token;
	auto started = token.get_future();
	auto pending =
		graph.external<int>([&](Completion<int> done, std::stop_token) { token.set_value(std::move(done)); });
	auto output = graph.produce([](Team&, int) -> int { std::abort(); }, pending);
	auto [receipt, future] = test::run(pool, std::move(graph), output);
	auto finish = started.get();
	receipt.stop.request_stop();
	finish(1);
	auto result = future.get();
	REQUIRE_FALSE(result);
	CHECK(result.error().code == Errc::cancelled);
}

TEST_CASE("only live fanout splits a serial chain")
{
	std::atomic<int> discarded{0};
	std::weak_ptr<int> capture;
	{
		Executor pool(2);
		Graph graph;
		auto arg = graph.input(8);
		auto first = graph.produce([](Team&, int x) { return x + 1; }, arg);
		auto value = std::make_shared<int>(4);
		capture = value;
		graph.produce(
			[&, held = std::move(value)](Team&, int x)
			{
				++discarded;
				return x + *held;
			},
			first);
		auto second = graph.produce([](Team&, int x, int y) { return x * y; }, first, arg);
		auto [receipt, future] = test::run(pool, std::move(graph), second);
		CHECK(receipt.live_products == 3);
		CHECK(receipt.batches == 1);
		CHECK(test::take(future.get()) == 72);
	}
	CHECK(discarded == 0);
	CHECK(capture.expired());
}

TEST_CASE("shared producers run once and branches can cooperatively join")
{
	for (unsigned width : {1, 2, 4})
	{
		Executor pool(width);
		auto owner = std::this_thread::get_id();
		for (int iteration = 0; iteration < 32; ++iteration)
		{
			Graph graph;
			std::atomic<int> calls{0};
			auto source = graph.produce([&](Team&) { return ++calls; });
			auto branch = [=](Team& team, int x)
			{
				std::array<std::atomic<unsigned>, 37> visits{};
				auto caller = std::this_thread::get_id();
				bool on_caller = false;
				team.lanes(visits.size(),
					[&](unsigned i) noexcept
					{
						++visits[i];
						if (!i) on_caller = caller == std::this_thread::get_id();
					});
				for (auto& count : visits)
					if (count != 1) return 0;
				return on_caller && caller != owner && team.size() == width ? x : 0;
			};
			auto a = graph.produce(branch, source);
			auto b = graph.produce(branch, source);
			auto join = graph.produce([](Team&, int l, int r) { return l + r; }, a, b);
			auto [receipt, future] = test::run(pool, std::move(graph), join);
			CHECK(receipt.batches == 4);
			REQUIRE(test::take(future.get()) == 2);
			CHECK(calls == 1);
		}
	}
}

TEST_CASE("cross-submission reads cannot alias recycled products")
{
	Executor pool(1);
	Graph graph;
	auto input = graph.input(std::make_unique<int>(19));
	auto [receipt, future] = test::run(pool, std::move(graph), input);
	CHECK(receipt.batches == 0);
	auto number = test::take(future.get());
	CHECK(*number == 19);
	Graph other;
	auto id = [](Team&, auto const& x)
	{
		return *x;
	};
	auto foreign = other.produce(id, input);
	auto result = std::move(other).submit(pool, foreign, [](Result<int>) noexcept {});
	REQUIRE_FALSE(result.has_value());
	CHECK(result.error().code == Errc::invalid);
}

TEST_CASE("failure skips consumers and preserves the producer error")
{
	Executor pool(3);
	Graph graph;
	auto error = graph.produce([](Team&) -> Result<int> { return fail(Errc::decode, "producer", 5); });
	auto good = graph.produce([](Team&) { return 42; });
	bool consumed = false;
	auto result = graph.produce(
		[&](Team&, int, int)
		{
			consumed = true;
			return 1;
		},
		good, error);
	auto outcome = test::run(pool, std::move(graph), result).second.get();
	REQUIRE_FALSE(outcome.has_value());
	CHECK(outcome.error().code == Errc::decode);
	CHECK(outcome.error().detail == 5);
	CHECK_FALSE(consumed);
}

TEST_CASE("a cancelled running pass cannot publish its result")
{
	Executor pool(1);
	Graph graph;
	std::latch entered{1}, resume{1};
	auto value = graph.produce(
		[&](Team&)
		{
			entered.count_down();
			resume.wait();
			return 56;
		});
	auto [receipt, future] = test::run(pool, std::move(graph), value);
	entered.wait();
	receipt.stop.request_stop();
	resume.count_down();
	auto outcome = future.get();
	REQUIRE_FALSE(outcome.has_value());
	CHECK(outcome.error().code == Errc::cancelled);
}

TEST_CASE("a late fork keeps its own failure and obeys outer cancellation")
{
	Executor pool(2);
	for (bool cancel : {false, true})
	{
		Graph graph;
		std::latch entered{1}, resume{1};
		auto demand = graph.produce(
			[&](Team& team)
			{
				Graph scope;
				auto a = scope.produce(
					[&](Team& inner) -> Result<int>
					{
						entered.count_down();
						resume.wait();
						if (inner.cancelled()) return fail(Errc::cancelled, "nested");
						return fail(Errc::font, "font", 12);
					});
				auto b = scope.produce([](Team&) { return 1; });
				auto join = scope.produce([](Team&, int x, int y) { return x + y; }, a, b);
				return std::move(scope).resolve(team, join);
			});
		auto [receipt, future] = test::run(pool, std::move(graph), demand);
		entered.wait();
		if (cancel) receipt.stop.request_stop();
		resume.count_down();
		auto result = future.get();
		REQUIRE_FALSE(result.has_value());
		CHECK(result.error().code == (cancel ? Errc::cancelled : Errc::font));
		if (!cancel) CHECK(result.error().detail == 12);
	}
}
