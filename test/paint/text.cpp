#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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
