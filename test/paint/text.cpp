#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <future>
#include <latch>
#include <memory>
#include <span>
#include <utility>
#include <doctest/doctest.h>

import retinue.test;
import retinue.raster;

using namespace retinue::paint;
using namespace retinue::compute;
using test::take;

namespace
{

	Face roboto()
	{
		return take(Face::open("assets/fonts/roboto/Roboto-Regular.ttf"));
	}

	Text sample()
	{
		std::array chain{take(Face::open("assets/poe2/overlay/Fontin-SmallCaps.ttf")), roboto()};
		return take(shape("A\xD0\x87"
						  "b",
			{chain, 22}));
	}

} // namespace

TEST_CASE("a fallback run keeps its own glyph storage through queued rendering")
{
	auto text = sample();
	CHECK(text->missing.empty());
	REQUIRE(text->runs.size() == 3);
	CHECK(text->ink.width >= text->width);
	REQUIRE(text->lines.size() == 1);
	CHECK(text->lines[0].end == 4);
	Recorder rec;
	rec.draw(Label{text, {3, 2}, {0xffffffff}});
	text.reset();
	auto scene = take(std::move(rec).finish());
	Extent size{180, 52};
	Output surface(size, 1.25);
	Executor pool(3);
	Graph graph;
	auto result = take(surface.prepare(take(Buffer::allocate(size)), {})).encode(graph, std::move(scene));
	auto frame = take(test::run(pool, std::move(graph), result).second.get());
	auto pixels = frame.buffer().pixels();
	CHECK(std::ranges::count_if(pixels, [](auto pixel) { return pixel != 0; }) > 20);
}

TEST_CASE("repeated independently shaped labels earn one tintable mask only through accepted demand")
{
	constexpr Extent size{640, 256};
	std::array faces{roboto()};
	Output cached(size), direct(size);
	Executor parallel(3), serial(1);
	auto check = [&](unsigned count, double phase, TextInk color, bool accept = true)
	{
		Recorder rec;
		for (unsigned i = 0; i < count; ++i)
			rec.draw(Label{take(shape("812", {faces, 16})), {phase + 120 * (i % 5), 8.5 + 32 * (i / 5)}, color});
		auto scene = take(std::move(rec).finish());
		auto render = [&](Output& output, Executor& pool)
		{
			Graph graph;
			auto encoded = take(output.prepare(take(Buffer::allocate(size)), Damage(size))).encode(graph, scene);
			auto frame = take(test::run(pool, std::move(graph), encoded).second.get());
			REQUIRE(output.present(frame, [&](auto const&, auto const&) noexcept { return accept; }) == accept);
			return std::move(frame).release();
		};
		auto expected = render(direct, serial);
		auto actual = render(cached, parallel);
		CHECK(std::ranges::equal(expected.pixels(), actual.pixels()));
		CHECK(direct.layer_bytes() == 0);
	};
	check(16, 30.25, 0xffffffff, false);
	CHECK(cached.layer_bytes() == 0);
	check(4, 30.25, 0xffffffff);
	CHECK(cached.layer_bytes() == 0);
	check(4, 20.25, 0xff00ffff);
	auto bytes = cached.layer_bytes();
	REQUIRE(bytes > 0);
	check(20, 10.25, 0xffff00ff);
	CHECK(cached.layer_bytes() == bytes);
	check(1, 30.75, 0xffffffff);
	CHECK(cached.layer_bytes() == bytes);
	check(12, 30.25 + 1e-12, 0xffffffff);
	CHECK(cached.layer_bytes() == bytes);
	check(12, 30.25 + 1.0 / 4096, 0xffffffff);
	CHECK(cached.layer_bytes() > bytes);
	cached.clear_layers();
	check(20, 30.25, 0x80808080);
	TextInk span{0xff00ffff};
	span.append(1, 2, {0xffff00ff});
	check(20, 30.25, span);
	CHECK(cached.layer_bytes() == 0);
}

TEST_CASE("accepted device phase churn backs off run probing and repeated ink restores it")
{
	constexpr Extent size{640, 480};
	std::array faces{roboto()};
	auto text = take(shape("42", {faces, 16}));
	Output output(size);
	Executor pool(3);
	auto issue = [&](unsigned batch, bool accept = true)
	{
		Recorder rec;
		for (unsigned i = 0; i < 80; ++i)
		{
			double phase = batch ? (80 * batch + i) / 1024.0 : 0;
			rec.draw(Label{text, {32.0 + 80 * (i % 8) + phase, 24.0 + 40 * (i / 8)}, {0xffffffff}});
		}
		Graph graph;
		auto pass = take(output.prepare(take(Buffer::allocate(size)), Damage(size)));
		auto root = std::move(pass).encode(graph, take(std::move(rec).finish()));
		auto frame = take(test::run(pool, std::move(graph), root).second.get());
		REQUIRE(output.present(frame, [&](auto const&, auto const&) noexcept { return accept; }) == accept);
		return output.layer_bytes();
	};
	CHECK(issue(1) == 0);
	CHECK(issue(2) == 0);
	SUBCASE("many uses within one frame")
	{
		CHECK(issue(0, false) == 0);
		CHECK(issue(0) == 0);
		CHECK(issue(0) > 0);
	}
	SUBCASE("one use per phase recurring across frames")
	{
		CHECK(issue(3) == 0);
		CHECK(issue(3, false) == 0);
		CHECK(issue(3) == 0);
		for (int i = 0; i < 7; ++i) CHECK(issue(3) == 0);
		CHECK(issue(3) > 0);
	}
}

TEST_CASE("publishing run evidence keeps live layer products but never pins their source")
{
	constexpr Extent size{480, 180};
	std::array faces{roboto()};
	auto text = take(shape("18", {faces, 16}));
	Recorder tile;
	tile.draw({{0, 0, 80, 80}, {0xff804020}});
	auto layer = take(std::move(tile).finish());
	constexpr auto layer_bytes = 80 * 80 * 4;
	Output output(size);
	auto show = [&](Executor& pool, unsigned count)
	{
		Recorder rec;
		if (layer) rec.place(layer, {}, {}, 0.5);
		for (unsigned i = 0; i < count; ++i) rec.draw(Label{text, {100.25 + 40 * i, 22.5}, {0xffffffff}});
		Graph graph;
		auto pass = take(output.prepare(take(Buffer::allocate(size)), Damage(size)));
		auto root = std::move(pass).encode(graph, take(std::move(rec).finish()));
		auto frame = take(test::run(pool, std::move(graph), root).second.get());
		CHECK((frame.buffer().pixels()[0] != 0) == bool(layer));
		REQUIRE(output.present(frame, [](auto const&, auto const&) noexcept { return true; }));
		return output.layer_bytes();
	};
	std::size_t bytes;
	{
		Executor pool(3);
		CHECK(show(pool, 4) == layer_bytes);
		bytes = show(pool, 4);
		REQUIRE(bytes > layer_bytes);
		CHECK(show(pool, 1) == bytes);
		CHECK(show(pool, 1) == bytes);
		// Result delivery precedes task teardown. Join before testing whether
		// the output itself keeps the source alive.
	}
	std::weak_ptr<List const> owner = layer;
	layer.reset();
	CHECK(owner.expired());
	Executor next(3);
	CHECK(show(next, 1) == bytes - layer_bytes);
}

TEST_CASE("new run phases cannot grow past their share of a small output budget")
{
	constexpr Extent size{800, 400};
	constexpr std::size_t allowance = size.width * size.height / 2;
	std::array faces{roboto()};
	auto text = take(shape("123456789", {faces, 52}));
	Output output(size);
	Executor pool(3);
	std::size_t first{};
	for (unsigned phase = 0; phase < 32; ++phase)
	{
		Recorder rec;
		for (unsigned i = 0; i < 10; ++i)
			rec.draw(Label{text, {50.0 + 400 * (i % 2) + phase / 32.0, 10.0 + 80 * (i / 2)}, {0xffffffff}});
		Graph graph;
		auto pass = take(output.prepare(take(Buffer::allocate(size)), Damage(size)));
		auto root = std::move(pass).encode(graph, take(std::move(rec).finish()));
		auto frame = take(test::run(pool, std::move(graph), root).second.get());
		REQUIRE(output.present(frame, [](auto const&, auto const&) noexcept { return true; }));
		if (!phase) first = output.layer_bytes();
		CHECK(output.layer_bytes() <= allowance);
	}
	REQUIRE(first * 32 > allowance);
	output.resize(size, 1.25);
	CHECK(output.layer_bytes() == 0);
}

TEST_CASE("only accepted stable repairs can prepare glyph coverage, without borrowing the backing")
{
	constexpr Extent extent{320, 96};
	std::array faces{roboto()};
	auto scene = [&](char const* value)
	{
		Recorder fragment;
		fragment.draw(Label{take(shape(value, {faces, 18})), {36.25, 30.5}, {0xffffffff}});
		return take(std::move(fragment).finish());
	};
	auto ink = scene("Repeated paint");
	Output output(extent, 1.2);
	Executor pool(3);
	auto render = [&](Scene const& old, Scene const& current, bool accept = true)
	{
		Graph graph;
		auto pass = take(output.prepare(take(Buffer::allocate(extent)), {}));
		auto root = graph.produce([&](Team& team) { return std::move(pass).render(team, old, current); });
		auto frame = take(test::run(pool, std::move(graph), root).second.get());
		REQUIRE(output.present(frame, [&](auto const&, auto const&) noexcept { return accept; }) == accept);
		return std::move(frame).release();
	};
	auto fresh = render({}, ink);
	render(ink, ink, false);
	render(ink, ink);
	{
		Executor slack(2);
		output.prepare_optional(slack);
	}
	CHECK(output.layer_bytes() == 0);
	render(ink, ink);
	auto frozen = take(output.prepare(take(Buffer::allocate(extent)), {}));
	{
		Executor slack(2);
		output.prepare_optional(slack);
	}
	REQUIRE(output.layer_bytes() > 0);
	// The next plan took its snapshot before completion. It must still
	// draw directly and keep the finished job available for a later frame.
	Graph work;
	auto demand = work.produce([&](Team& team) { return std::move(frozen).render(team, ink, ink); });
	auto already_issued = take(test::run(pool, std::move(work), demand).second.get());
	CHECK(std::ranges::equal(fresh.pixels(), already_issued.buffer().pixels()));
	REQUIRE(output.present(already_issued, [](auto const&, auto const&) noexcept { return true; }));
	REQUIRE(output.layer_bytes() > 0);
	auto hot = render(ink, ink);
	// The same outline on a small private target may round edge alpha
	// one level differently. Solid pixels and premultiplication stay exact.
	CHECK(std::ranges::equal(fresh.pixels(), hot.pixels(),
		[](auto direct, auto prepared)
		{
			auto alpha = int(direct >> 24);
			if (alpha == 0 || alpha == 255) return direct == prepared;
			auto sampled = int(prepared >> 24);
			return std::abs(alpha - sampled) <= 1 && prepared == sampled * 0x01010101u;
		}));
	auto repeated = render(ink, ink);
	CHECK(std::ranges::equal(hot.pixels(), repeated.pixels()));
	auto replacement = scene("Replacement");
	auto changed = render(ink, replacement);
	CHECK_FALSE(std::ranges::equal(changed.pixels(), hot.pixels()));
	CHECK(output.layer_bytes() == 0);
	render(replacement, replacement);
	render(replacement, replacement);
	{
		Executor slack(2);
		output.prepare_optional(slack);
		output.clear_layers();
	}
	CHECK(output.layer_bytes() == 0);
}

TEST_CASE("interrupted glyph jobs retry on idle frames and keep earlier coverage")
{
	// Fit both batches in the coverage budget, but not in one job.
	constexpr Extent extent{640, 384};
	std::array faces{roboto()};
	auto text = take(shape("Repeated paint", {faces, 18}));
	Recorder page;
	for (int i = 0; i < 12; ++i) page.draw(Label{text, {20, 8. + i * 26}, {0xffffffff}});
	auto ink = take(std::move(page).finish());
	Output output(extent);
	Executor pool(2);
	auto render = [&]
	{
		Graph graph;
		auto pass = take(output.prepare(take(Buffer::allocate(extent)), {}));
		auto job = graph.produce([&](Team& team) { return std::move(pass).render(team, ink, ink); });
		auto frame = take(test::run(pool, std::move(graph), job).second.get());
		CHECK(output.present(frame, [](auto const&, auto const&) noexcept { return true; }));
		return std::move(frame).release();
	};
	auto interrupt = [&]
	{
		// Queue the optional job behind occupied lanes. Required paint
		// withdraws the job before it can finish a single label.
		std::latch entered(2), resume(1);
		Executor slack(2);
		Graph gate;
		auto job = gate.produce(
			[&](Team& team)
			{
				team.lanes(2,
					[&](unsigned) noexcept
					{
						entered.count_down();
						resume.wait();
					});
				return true;
			});
		auto done = test::run(slack, std::move(gate), job).second;
		entered.wait();
		output.prepare_optional(slack);
		auto direct = render();
		resume.count_down();
		CHECK(take(done.get()));
		return direct;
	};
	auto idle = [&]
	{
		Executor slack(2);
		output.prepare_optional(slack);
		output.prepare_optional(slack); // Same accepted frame, not a second opportunity.
	};
	auto fresh = render();
	render();
	auto direct = interrupt();
	CHECK(std::ranges::equal(fresh.pixels(), direct.pixels()));
	CHECK(output.layer_bytes() == 0);
	idle();
	render();
	interrupt();
	idle();
	render();
	idle();
	CHECK(output.layer_bytes() == 0);
	render();
	idle();
	auto partial = output.layer_bytes();
	REQUIRE(partial > 0);
	render();
	auto held = interrupt();
	CHECK(output.layer_bytes() == partial);
	idle();
	auto retry = render();
	CHECK(std::ranges::equal(held.pixels(), retry.pixels()));
	idle();
	CHECK(output.layer_bytes() > partial);
}

TEST_CASE("caret positions are grapheme boundaries even with combining marks and ligatures")
{
	std::array chain{roboto()};
	auto text = take(shape("e\xCC\x81"
						   "fi",
		{chain, 18}));
	REQUIRE(text->lines.size() == 1);
	auto& line = text->lines.front();
	REQUIRE(line.clusters.size() == 3);
	CHECK(line.clusters.front().end == 3);
	for (auto index : {0u, 3u, 4u, 5u}) CHECK(line.hit(line.caret(index)) == index);
	CHECK(line.caret(1) == line.caret(0));
}

TEST_CASE("bidirectional logical clusters retain visual leading and trailing edges")
{
	std::array chain{roboto()};
	auto text = take(shape("\xD7\x90\xD7\x91", {chain, 16}));
	REQUIRE(text->lines.size() == 1);
	auto& line = text->lines.front();
	REQUIRE(line.clusters.size() == 2);
	CHECK(line.caret(0) > line.caret(2));
	CHECK(line.caret(2) > line.caret(4));
	CHECK(line.hit(0) == 4);
	CHECK(text->missing.size() == 2);
}

TEST_CASE("soft wraps and explicit empty lines do not discard source ranges")
{
	std::array chain{roboto()};
	auto single = take(shape("red ", {chain, 16}));
	auto text = take(shape("red red\r\n\nend\n", {chain, 16, single->width + 1}));
	REQUIRE(text->lines.size() == 5);
	CHECK(text->lines[0].end == 4);
	CHECK(text->lines[1].end == 7);
	CHECK(text->lines[2].begin == 9);
	CHECK(text->lines[2].end == 9);
	CHECK(text->lines[3].begin == 10);
	CHECK(text->lines[4].begin == 14);
	CHECK(text->lines[4].baseline > text->lines[3].baseline);
	auto empty = take(shape({}, {chain, 16}));
	CHECK(empty->width == 0);
	CHECK(empty->height > 0);
}

TEST_CASE("unusable assets and invalid text settings are explicit failures")
{
	CHECK_FALSE(Face::open("assets/fonts/not-a-font").has_value());
	CHECK_FALSE(shape("word", {{}, 14}).has_value());
	std::array chain{roboto()};
	CHECK_FALSE(shape("word", {chain, 12, 0}).has_value());
	std::array bytes{std::byte{0}, std::byte{1}};
	CHECK_FALSE(Image::decode(bytes).has_value());
}
