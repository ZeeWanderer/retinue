#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.raster;

using namespace retinue::paint;
using namespace retinue::compute;
using test::take;

namespace
{

	constexpr Extent size{128, 96};
	constexpr auto attach = [](Buffer const&, Damage const&) noexcept
	{
		return true;
	};

	Buffer allocate()
	{
		return take(Buffer::allocate(size));
	}

	Candidate draw(Executor& pool, retinue::Result<Pass> pass, Scene scene)
	{
		Graph g;
		auto product = take(std::move(pass)).encode(g, std::move(scene));
		return take(test::run(pool, std::move(g), product).second.get());
	}

	std::int64_t area(Damage const& region)
	{
		std::int64_t n = 0;
		for (auto r : region.boxes()) n += (r.x2 - r.x1) * (r.y2 - r.y1);
		return n;
	}

	Scene tile()
	{
		Recorder rec;
		rec.draw({{0, 0, 34, 34}, {0xff102030}});
		rec.draw({{1, 2, 23, 21}, {0x80ffffff}, 5});
		rec.draw({{4, 4, 18, 16}, {0xff20ff20}, 3, 2});
		return take(std::move(rec).finish());
	}

	Scene page(Scene const& child, int step)
	{
		Recorder rec;
		rec.draw({{0, 0, 64, 56}, {0x80303030}});
		rec.place(child, {step * 2., 3}, Rect{0, 0, 67, 27});
		return take(std::move(rec).finish());
	}

} // namespace

TEST_CASE("inset shadows preserve the center, exterior and placement in the backing")
{
	Executor pool(3);
	Recorder rec;
	rec.inner_shadow({{0, 0, 40, 40}, {0xff46d234}, 4, 1, 20});
	rec.inner_shadow({{50, 0, 60, 42}, {0xff00aa00}, 6, 2, 9});
	auto ink = take(std::move(rec).finish());
	REQUIRE(ink->ops().size() == 2);
	CHECK_FALSE(ink->facts().opaque_base);
	Recorder page;
	page.place(ink, {5, 7});
	Output target(size);
	auto result = draw(pool, target.prepare(allocate(), {}), take(std::move(page).finish()));
	auto alpha = [&](unsigned x, unsigned y)
	{
		return result.buffer().pixels()[y * size.width + x] >> 24;
	};
	CHECK(alpha(4, 27) == 0);
	CHECK(alpha(5, 7) == 0);
	CHECK(alpha(5, 27) > alpha(9, 27));
	CHECK(alpha(25, 27) == 0);
	CHECK(alpha(55, 27) > alpha(60, 27));
	CHECK(alpha(80, 27) == 0);
	CHECK(alpha(115, 27) == 0);
}

TEST_CASE("a deep inset on a narrow capsule does not fade to clear at the centre")
{
	Executor pool(2);
	Recorder rec;
	rec.inner_shadow({{4, 4, 88, 20}, {0xff008800}, 8, 10, 10});
	auto ink = take(std::move(rec).finish());
	Output output(size);
	auto frame = draw(pool, output.prepare(allocate(), {}), ink);
	auto pixels = frame.buffer().pixels();
	for (int y : {13, 14}) CHECK((pixels[y * size.width + 30] >> 24) >= 100);
}

TEST_CASE("soft rounded insets have continuous joins and respect fractional placement on local repair")
{
	Executor pool(3);
	for (auto scale : {1., 1.2, 1.25})
	{
		CAPTURE(scale);
		constexpr Rect box{4.25, 4.5, 88, 60};
		Recorder rec;
		rec.inner_shadow({box, {0xa8006a03}, 7, 3, 12});
		auto ink = take(std::move(rec).finish());
		Output output(size, scale);
		auto first = draw(pool, output.prepare(allocate(), {}), ink);
		auto alpha = [&](int x, int y)
		{
			return int(first.buffer().pixels()[y * size.width + x] >> 24);
		};
		CHECK(alpha(0, 0) == 0);
		CHECK(alpha(int(box.x * scale), int(box.y * scale)) == 0);
		CHECK(alpha(int(40 * scale), int(22 * scale)) == 0);
		int y = int(box.y * scale) + 2;
		int middle = int(40 * scale);
		CHECK(alpha(middle, y) > 75);
		CHECK(alpha(middle, y) > alpha(middle, y + 4));
		// Along a straight edge the tangent points must not leave lighter lines.
		for (int x = int((box.x + 12) * scale); x < int((box.right() - 12) * scale); ++x)
			CHECK(std::abs(alpha(x, y) - alpha(middle, y)) <= 3);
		std::vector reference(first.buffer().pixels().begin(), first.buffer().pixels().end());
		REQUIRE(output.present(first, attach));
		Damage patch;
		patch.include({10, 4, 16, 19});
		patch.include({84, 52, 38, 32});
		auto second = draw(pool, output.prepare(std::move(first).release(), patch), ink);
		CHECK(std::ranges::equal(second.buffer().pixels(), reference));
	}
}

TEST_CASE("integer repair coverage preserves gaps and normalizes overlaps")
{
	Damage d;
	d.include({-0.1, 0, 2.3, 3});
	d.include({1, 2, 2, 3});
	d.include({100, 0, 2, 1});
	d.clip(size);
	CHECK(area(d) == 15);
}

TEST_CASE("only a full opaque first draw can replace clearing a reused target")
{
	Executor pool(3);
	auto check = [&](Shape shape, Rect clip, double opacity = 1.)
	{
		Recorder base;
		base.draw(shape);
		Recorder root;
		root.place(take(std::move(base).finish()), {-2, -2}, clip, opacity);
		auto scene = take(std::move(root).finish());
		auto render = [&](std::uint32_t color)
		{
			constexpr auto count = size.width * size.height;
			auto pixels = std::make_shared<std::uint32_t[]>(count, color);
			auto buffer = take(Buffer::map(size, size.width, std::move(pixels), count));
			Output target(size, 1.25);
			return draw(pool, target.prepare(std::move(buffer), {}), scene);
		};
		auto reference = render(0);
		auto reused = render(0xffff00ff);
		CHECK(std::ranges::equal(reference.buffer().pixels(), reused.buffer().pixels()));
	};
	Rect full{0, 0, 103, 77};
	Shape fill{{2, 2, 103, 77}, {0xff102030}};
	check(fill, full);
	check(fill, {.25, 0, 103, 77});
	check(fill, full, .75);
	check({fill.rect, {0x80102030}}, full);
	check({fill.rect, fill.color, 12}, full);
	check({fill.rect, fill.color, 0, 2}, full);
	check({{2, 2, 102.2, 77}, fill.color}, full);
}

TEST_CASE("one output can repair different backing ages without propagating repair as damage")
{
	Executor pool(4);
	Output target(size, 1.25);
	auto card = tile();
	Buffer buffers[]{allocate(), allocate(), allocate()};
	for (int i = 0; i < 12; ++i)
	{
		auto scene = page(card, i);
		Damage delta;
		delta.include({(i - 1) * 2.5, 3.75, 45, 30});
		delta.clip(size);
		auto pass = target.prepare(std::move(buffers[i % 3]), delta);
		REQUIRE(pass.has_value());
		if (i >= 3)
		{
			CHECK(area(pass->repairs()) > area(delta));
			CHECK(area(pass->repairs()) < size.width * size.height);
		}
		auto result = draw(pool, std::move(pass), scene);
		Output full(size, 1.25);
		auto reference = draw(pool, full.prepare(allocate(), {}), scene);
		REQUIRE(std::ranges::equal(reference.buffer().pixels(), result.buffer().pixels()));
		std::int64_t submitted = 0;
		REQUIRE(target.present(result,
			[&](Buffer const&, Damage const& changes) noexcept
			{
				submitted = area(changes);
				return true;
			}));
		CHECK(submitted == (i ? area(delta) : size.width * size.height));
		buffers[i % 3] = std::move(result).release();
	}
}

TEST_CASE("stale, rejected and detached images never advance publication")
{
	Executor pool(2);
	Output output(size);
	auto scene = tile();
	auto older = output.prepare(allocate(), {});
	auto newer = output.prepare(allocate(), {});
	auto ready = draw(pool, std::move(newer), scene);
	auto stale = draw(pool, std::move(older), scene);
	auto calls = 0;
	auto host = [&](Buffer const&, Damage const&) noexcept
	{
		++calls;
		return true;
	};
	CHECK_FALSE(output.present(stale, host));
	REQUIRE(output.present(ready, host));
	CHECK_FALSE(output.present(ready, host));
	auto reused = output.prepare(std::move(ready).release(), {});
	REQUIRE(reused.has_value());
	CHECK(reused->repairs().empty());
	auto rejected = draw(pool, std::move(reused), scene);
	CHECK_FALSE(output.present(rejected, [](Buffer const&, Damage const&) noexcept { return false; }));
	auto retry = output.prepare(std::move(rejected).release(), {});
	REQUIRE(retry.has_value());
	CHECK(area(retry->repairs()) == size.width * size.height);
	output.revoke();
	auto late = draw(pool, std::move(retry), scene);
	CHECK_FALSE(output.present(late, host));
	CHECK(calls == 1);
}

TEST_CASE("mapped backing respects stride, clipping and the host lane on a single worker")
{
	Executor pool(1);
	Output output(size);
	constexpr auto words = (size.width + 3) * size.height;
	auto bytes = std::make_shared<std::uint32_t[]>(words);
	std::fill_n(bytes.get(), words, 0xdeadbeef);
	auto mapping = take(Buffer::map(size, size.width + 3, bytes, words));
	auto frame = draw(pool, output.prepare(std::move(mapping), {}), page(tile(), 2));
	REQUIRE(output.present(frame, attach));
	CHECK(bytes[0] == 0x80181818u);
	CHECK(bytes[(size.width + 3) * 3 + 4] == 0xff102030u);
	CHECK(bytes[(size.width + 3) * 27 + 4] == 0x80181818u);
	CHECK(bytes[size.width - 1] == 0u);
	CHECK(bytes[size.width] == 0xdeadbeefu);
	CHECK(bytes[words - 1] == 0xdeadbeefu);
}

TEST_CASE("invalid drawing and output geometry return errors before dispatch")
{
	Recorder recorder;
	recorder.draw({{0, 1, 20, 22}, {0xff000000}, -1});
	CHECK_FALSE(std::move(recorder).finish().has_value());
	CHECK_FALSE(Buffer::allocate({-1, 3}).has_value());
	CHECK_FALSE(Buffer::map(size, 127, std::make_shared<std::uint32_t[]>(1), 1).has_value());
	Output output(size);
	Damage invalid;
	invalid.include({0, 0, 1.e10, 3});
	CHECK_FALSE(output.prepare(allocate(), invalid).has_value());
}

TEST_CASE("a resampled frame asset survives release of its original pixels")
{
	auto picture = []
	{
		std::ifstream file("assets/poe2/overlay/frames/close.png", std::ios::binary | std::ios::ate);
		REQUIRE(file.good());
		auto size = file.tellg();
		REQUIRE(size > 0);
		std::vector<std::byte> data(static_cast<std::size_t>(size));
		file.seekg(0);
		file.read(reinterpret_cast<char*>(data.data()), size);
		REQUIRE(file.good());
		auto src = take(Image::decode(data));
		return take(src.resample(38, 38));
	}();
	REQUIRE(picture.width() == 38);
	REQUIRE(picture.height() == 38);
	Recorder recorder;
	recorder.draw(Picture{std::move(picture), {16, 12, 38, 38}});
	Output output(size);
	Executor pool(2);
	auto frame = draw(pool, output.prepare(allocate(), {}), take(std::move(recorder).finish()));
	auto pixels = frame.buffer().pixels();
	CHECK(std::ranges::count_if(pixels, [](auto pixel) { return pixel != 0; }) > 10);
	CHECK(pixels[0] == 0u);
}

TEST_CASE("two placements share one isolated producer; only accepted output can supply history")
{
	Recorder source;
	source.draw({{0, 0, 20, 24}, {0xffff0000}});
	source.draw({{12, 0, 20, 24}, {0xff0000ff}});
	auto group = take(std::move(source).finish());
	auto independent = tile();
	Output target(size);
	Executor pool(4);
	for (int i = 0; i < 3; ++i)
	{
		Recorder panel;
		auto opacity = i == 2 ? 0.25 : 0.5;
		panel.place(group, {double(i), 0}, {}, opacity);
		panel.place(group, {50, 0}, {}, opacity);
		panel.place(independent, {0, 45}, {}, opacity);
		Graph graph;
		auto root = take(target.prepare(allocate(), Damage(size))).encode(graph, take(std::move(panel).finish()));
		auto [receipt, future] = test::run(pool, std::move(graph), root);
		auto result = take(future.get());
		CHECK(receipt.live_products == 3);
		CHECK(receipt.batches == (i == 2 ? 1 : 3));
		auto pixels = result.buffer().pixels();
		CHECK(pixels[1 + i] == pixels[51]);
		CHECK(pixels[15 + i] == pixels[65]);
		CHECK((pixels[15 + i] & 0x00ff0000u) == 0);
		auto alpha = pixels[15 + i] >> 24;
		CHECK(alpha == (pixels[1 + i] >> 24));
		CHECK(alpha == (i == 2 ? 64 : 128));
		if (i == 1) REQUIRE(target.present(result, attach));
	}
}

TEST_CASE("under pressure the index keeps current samples then older admissions in order")
{
	Executor pool(2);
	Output target(size);
	auto make = [](double width)
	{
		Recorder rec;
		rec.draw({{0, 0, width, 96}, {0xff113355}});
		return take(std::move(rec).finish());
	};
	auto a = make(63), b = make(64), c = make(64);
	auto frame = [&](Scene const& source)
	{
		Recorder panel;
		panel.place(source, {}, {}, 0.5);
		auto image = draw(pool, target.prepare(allocate(), Damage(size)), take(std::move(panel).finish()));
		REQUIRE(target.present(image, attach));
	};
	constexpr auto column = 96 * sizeof(std::uint32_t);
	frame(a);
	frame(b);
	CHECK(target.layer_bytes() == 127 * column);
	// The budget fits C and B exactly. Retaining A instead would leave a gap.
	frame(c);
	CHECK(target.layer_bytes() == 128 * column);
	frame(c);
	CHECK(target.layer_bytes() == 128 * column);
	b.reset();
	frame(c);
	CHECK(target.layer_bytes() == 64 * column);
}

TEST_CASE("resize retires old pixels, preserves compatible samples and respects a smaller budget")
{
	Executor pool(2);
	Output target(size);
	Recorder local;
	local.draw({{0, 0, 32, 32}, {0xff113355}});
	Recorder group;
	group.place(take(std::move(local).finish()), {}, {}, 0.5);
	auto scene = take(std::move(group).finish());
	auto first = draw(pool, target.prepare(allocate(), {}), scene);
	REQUIRE(target.present(first, attach));
	auto bytes = target.layer_bytes();
	REQUIRE(bytes > 0);
	auto stale = draw(pool, target.prepare(allocate(), {}), scene);
	target.resize({64, 64}, 1.);
	CHECK_FALSE(target.present(stale, attach));
	CHECK(target.layer_bytes() == bytes);
	auto paint = [&](Extent extent)
	{
		auto image = draw(pool, target.prepare(take(Buffer::allocate(extent)), {}), scene);
		REQUIRE(target.present(image, attach));
	};
	paint({64, 64});
	CHECK(target.layer_bytes() == bytes);
	target.resize({16, 16}, 1.);
	paint({16, 16});
	CHECK(target.layer_bytes() <= 16 * 16 * sizeof(std::uint32_t));
	target.resize({48, 48}, 1.5);
	CHECK(target.layer_bytes() == 0);
}

TEST_CASE("a shared opacity group resolves each ancestor crop even at the same position")
{
	Recorder source;
	source.draw({{0, 0, 48, 24}, {0xff2040ff}});
	Recorder group;
	group.place(take(std::move(source).finish()), {}, {}, 0.5);
	auto repeated = take(std::move(group).finish());
	Recorder page;
	page.place(repeated, {8, 10}, Rect{8, 10, 16, 24});
	page.place(repeated, {8, 10}, Rect{40, 10, 16, 24});
	auto scene = take(std::move(page).finish());
	Executor pool(2);
	Output target(size);
	auto frame = draw(pool, target.prepare(allocate(), {}), scene);
	auto original = frame.buffer().pixels();
	CHECK((original[14 * size.width + 12] >> 24) == 128);
	CHECK(original[14 * size.width + 30] == 0);
	CHECK((original[14 * size.width + 48] >> 24) == 128);
	std::vector expected(original.begin(), original.end());
	REQUIRE(target.present(frame, attach));
	Damage patch;
	patch.include({9, 13, 4, 6});
	patch.include({46, 12, 5, 8});
	auto partial = draw(pool, target.prepare(std::move(frame).release(), patch), scene);
	CHECK(std::ranges::equal(expected, partial.buffer().pixels()));
}

TEST_CASE("flat trend lines survive culling and inherit the enclosing clip")
{
	Path path;
	path.move(0, 5).line(50, 5);
	Recorder inner;
	inner.vector(path, {1, 2}, {0xffffffff}, 2);
	Recorder root;
	root.place(take(std::move(inner).finish()), {4, 6}, Rect{10, 0, 12, 24});
	Output surface(size, 1);
	Executor pool(2);
	auto ready = draw(pool, surface.prepare(allocate(), {}), take(std::move(root).finish()));
	auto pixels = ready.buffer().pixels();
	CHECK(pixels[12 * size.width + 14] == 0xffffffff);
	CHECK(pixels[13 * size.width + 14] == 0xffffffff);
	CHECK(pixels[14 * size.width + 14] == 0);
	CHECK(pixels[13 * size.width + 26] == 0);
}

TEST_CASE("nested groups are composed before parent opacity and obey the parent's clip")
{
	Recorder inner;
	inner.draw({{0, 0, 24, 24}, {0xffffffff}});
	Recorder outer;
	outer.place(take(std::move(inner).finish()), {4, 4}, {}, 0.5);
	Recorder root;
	root.place(take(std::move(outer).finish()), {12, 4}, Rect{20, 10, 10, 10}, 0.5);
	Output surface(size, 1.25);
	Executor pool(2);
	auto ready = draw(pool, surface.prepare(allocate(), {}), take(std::move(root).finish()));
	auto pixels = ready.buffer().pixels();
	CHECK(pixels[16 * size.width + 24] == 0);
	CHECK((pixels[16 * size.width + 26] >> 24) == 64);
	CHECK(pixels[16 * size.width + 38] == 0);
}

TEST_CASE("small repeated ink shares only the presented samples at the right position and scale")
{
	Executor pool(3);
	Output output(size);
	auto pages = [](unsigned count, double phase, bool cropped, double clip_width = 7.25)
	{
		Recorder page;
		for (unsigned i = 0; i < count; ++i)
		{
			Recorder cell;
			cell.draw({{0, 0, 12, 12}, {0xff315788}, 6});
			cell.inner_shadow({{0, 0, 12, 12}, {0x9928bf80}, 2, 1, 6});
			cell.draw({{1, 1, 10, 10}, {0xeedd8822}, 5, 1});
			auto x = i * 16 + phase;
			Rect clip{cropped ? x : x - .25, 0, cropped ? clip_width : 16., 24};
			page.place(take(std::move(cell).finish()), {x, 4.5}, clip);
		}
		return take(std::move(page).finish());
	};
	auto tiles = pages(6, .25, false);
	auto frame = [&](Scene scene, bool accept)
	{
		auto candidate = draw(pool, output.prepare(allocate(), Damage(size)), std::move(scene));
		auto attach = [accept](Buffer const&, Damage const&) noexcept
		{
			return accept;
		};
		CHECK(output.present(candidate, attach) == accept);
		return std::move(candidate).release();
	};
	frame(tiles, false);
	CHECK(output.layer_bytes() == 0);
	frame(pages(6, .25, true), true);
	CHECK(output.layer_bytes() == 0);
	// Even a clip flush with a fractional edge only partially covers its first pixel.
	frame(pages(6, .25, true, 12), true);
	CHECK(output.layer_bytes() == 0);
	auto direct = frame(pages(1, .25, false), true);
	CHECK(output.layer_bytes() == 0);
	frame(tiles, true);
	auto bytes = output.layer_bytes();
	REQUIRE(bytes > 0);
	CHECK(bytes <= size.width * size.height);
	auto hot = frame(tiles, true);
	CHECK(output.layer_bytes() == bytes);
	for (int y = 0; y < 24; ++y)
		for (int x = 0; x < 16; ++x)
		{
			auto a = direct.pixels()[y * size.width + x];
			auto b = hot.pixels()[y * size.width + x + 80];
			for (int shift : {0, 8, 16, 24}) CHECK(std::abs(int(a >> shift & 255) - int(b >> shift & 255)) <= 1);
		}
	// The mask carries no ink color, including when a single use borrows it.
	Recorder recolored;
	recolored.draw({{.25, 4.5, 12, 12}, {0xffe01215}, 6});
	auto red = take(std::move(recolored).finish());
	Output reference(size);
	auto fresh = draw(pool, reference.prepare(allocate(), Damage(size)), red);
	auto tinted = frame(red, true);
	CHECK(std::ranges::equal(tinted.pixels(), fresh.buffer().pixels()));
	CHECK(output.layer_bytes() == bytes);
	auto moved = frame(pages(6, .75, false), true);
	CHECK(output.layer_bytes() > bytes);
	CHECK(!std::ranges::equal(moved.pixels(), hot.pixels()));
	output.resize(size, 1.25);
	CHECK(output.layer_bytes() == 0);
	auto scaled = frame(tiles, true);
	CHECK(output.layer_bytes() > 0);
	CHECK(scaled.pixels()[12 * size.width + 107] != 0);
	output.clear_layers();
	CHECK(output.layer_bytes() == 0);
}

TEST_CASE("packaged symbols retain geometry and publish only accepted device renditions")
{
	Executor pool(2);
	Output target(size);
	auto icon = take(Asset::open(TEST_ART "/wfgui/ui/nav_builds.svg"));
	auto copy = icon;
	CHECK(copy == icon);
	CHECK_FALSE(icon.bitmap());
	CHECK(icon.width() == 48);
	CHECK(icon.height() == 48);
	auto render = [&](Asset const& source, double x, double side, bool accept)
	{
		Recorder rec;
		rec.draw(Picture{source, {x, 4.25, side, side}});
		auto frame = draw(pool, target.prepare(allocate(), Damage(size)), take(std::move(rec).finish()));
		auto commit = [accept](Buffer const&, Damage const&) noexcept
		{
			return accept;
		};
		CHECK(target.present(frame, commit) == accept);
		return std::move(frame).release();
	};
	render(icon, 1.25, 20, false);
	CHECK(target.layer_bytes() == 0);
	auto first = render(icon, 1.25, 20, true);
	auto bytes = target.layer_bytes();
	REQUIRE(bytes > 0);
	CHECK(std::ranges::any_of(first.pixels(), [](auto p) { return p != 0; }));
	auto moved = render(copy, 43.25, 20, true);
	CHECK(target.layer_bytes() == bytes);
	for (int y = 4; y < 25; ++y)
		for (int x = 1; x < 22; ++x)
			REQUIRE(first.pixels()[y * size.width + x] == moved.pixels()[y * size.width + x + 42]);
	auto shifted = render(copy, 43.75, 20, true);
	CHECK_FALSE(std::ranges::equal(shifted.pixels(), moved.pixels()));
	auto larger = render(icon, 43.25, 30, true);
	CHECK_FALSE(std::ranges::equal(larger.pixels(), moved.pixels()));
	auto other = take(Asset::open(TEST_ART "/wfgui/ui/zoomin.svg"));
	auto replaced = render(other, 43.25, 20, true);
	CHECK_FALSE(std::ranges::equal(replaced.pixels(), moved.pixels()));
	target.resize(size, 1.5);
	CHECK(target.layer_bytes() == 0);
	render(icon, 1.25, 20, true);
	CHECK(target.layer_bytes() > bytes);
}

TEST_CASE("nearest bitmap sampling is local to its own picture")
{
	Executor pool(2);
	Output target(size);
	auto image = take(Image::open(TEST_ART "/warframe/platinum.png"));
	Recorder rec;
	rec.draw(Picture{image, {0, 0, 37, 37}});
	rec.draw(Picture{image, {40, 0, 37, 37}, 0, Interpolation::none});
	rec.draw(Picture{image, {80, 0, 37, 37}});
	auto candidate = draw(pool, target.prepare(allocate(), {}), take(std::move(rec).finish()));
	auto pixels = candidate.buffer().pixels();
	bool different{};
	for (int y = 0; y < 37; ++y)
		for (int x = 0; x < 37; ++x)
		{
			auto i = y * size.width + x;
			different |= pixels[i] != pixels[i + 40];
			REQUIRE(pixels[i] == pixels[i + 80]);
		}
	CHECK(different);
}

TEST_CASE("a captured whole backing replaces its own smaller ink budget")
{
	Recorder tile;
	tile.draw({{0, 0, 128, 96}, {0xff332205}});
	for (int i = 0; i < 12; ++i) tile.draw({{3. + i * 10, 4, 8, 8}, {0xff2222cc}, 4});
	Recorder page;
	page.place(take(std::move(tile).finish()));
	auto scene = take(std::move(page).finish());
	Executor pool(2);
	Output output(size);
	for (int i = 0; i < 4; ++i)
	{
		auto f = draw(pool, output.prepare(allocate(), Damage(size)), scene);
		REQUIRE(output.present(f, attach));
		auto full = size.width * size.height * sizeof(std::uint32_t);
		if (i < 2)
		{
			CHECK(output.layer_bytes() > 0);
			CHECK(output.layer_bytes() < full);
		}
		else CHECK(output.layer_bytes() == full);
	}
}

TEST_CASE("an opaque capture needs an unobscured repair through every ancestor")
{
	Recorder tile;
	tile.draw({{0, 0, 48, 24}, {0xff004466}});
	for (int i = 0; i < 18; ++i) tile.draw({{2. * i, 2, 1, 20}, {0xff775599}});
	auto content = take(std::move(tile).finish());
	Recorder nest;
	nest.place(content, {3, 4});
	auto group = take(std::move(nest).finish());
	Executor pool(2);
	Output out(size);
	auto show = [&](bool cover, bool accept)
	{
		Recorder root;
		root.place(group, {31, 8});
		if (cover) root.draw({{81, 35, 12, 12}, {0xffff0000}});
		auto scene = take(std::move(root).finish());
		auto memory = std::make_shared<std::uint32_t[]>(160 * size.height);
		auto slot = take(Buffer::map(size, 160, memory, 160 * size.height));
		auto candidate = draw(pool, out.prepare(std::move(slot), Damage(size)), scene);
		CHECK(candidate.buffer().pixels()[35 * 160 + 81] == (cover ? 0xffff0000u : 0xff004466u));
		CHECK(out.present(candidate, [=](auto&, auto&) noexcept { return accept; }) == accept);
		// The host owns these pixels again, including the nontrivial stride.
		std::fill_n(memory.get(), 160 * size.height, 0u);
	};
	for (int i = 0; i < 4; ++i) show(true, true);
	CHECK(out.layer_bytes() == 0);
	show(false, false);
	CHECK(out.layer_bytes() == 0);
	show(false, true);
	CHECK(out.layer_bytes() == 48 * 24 * 4);
	show(false, true);
	show(true, true);
}

TEST_CASE("the runtime only promotes repeatedly repaired dense ink and tracks accepted sampling")
{
	auto dense = [](Color color)
	{
		Recorder rec;
		rec.draw({{0, 0, 48, 24}, color});
		for (int i = 0; i < 8; ++i) rec.draw({{2. + i * 5, 2, 4, 20}, {0xff20ff20}, 1});
		return take(std::move(rec).finish());
	};
	Output output(size);
	Executor pool(2);
	auto card = dense({0xffff0000});
	auto other = dense({0xff113355});
	auto buffer = allocate();
	auto paint = [&](double x, Damage damage, int producers, int products, bool accept = true, bool clear = false)
	{
		Recorder root;
		root.place(card, {x, 12});
		root.place(other, {x, 50});
		auto scene = take(std::move(root).finish());
		Graph g;
		auto target = take(output.prepare(std::move(buffer), damage)).encode(g, scene);
		auto [receipt, result] = test::run(pool, std::move(g), target);
		auto frame = take(result.get());
		CHECK(receipt.batches == producers);
		CHECK(receipt.live_products == products);
		Output direct(size);
		auto reference = draw(pool, direct.prepare(allocate(), {}), scene);
		CHECK(std::ranges::equal(frame.buffer().pixels(), reference.buffer().pixels()));
		if (clear) output.clear_layers();
		if (accept) REQUIRE(output.present(frame, attach));
		buffer = std::move(frame).release();
	};
	paint(0, Damage(size), 1, 1, false);
	paint(1, Damage(size), 1, 1);
	paint(2, Damage(size), 1, 1);
	// Promotion takes pixels from this repair; only the next frame imports them.
	paint(3, Damage(size), 1, 1);
	CHECK(output.layer_bytes() > 0);
	paint(3, {}, 1, 1);
	paint(4, Damage(size), 1, 3);
	paint(4.5, Damage(size), 1, 1);
	card = dense({0xff0000ff});
	paint(4, Damage(size), 1, 2);
	paint(4, Damage(size), 1, 2, true, true);
	CHECK(output.layer_bytes() == 0);
	paint(4, {}, 1, 1);
	paint(4, Damage(size), 1, 1);
}
