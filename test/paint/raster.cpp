#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <variant>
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

	Scene wrap(Scene child, unsigned depth = 1)
	{
		for (unsigned i = 0; i < depth; ++i)
		{
			Recorder parent;
			parent.place(std::move(child));
			child = take(std::move(parent).finish());
		}
		return child;
	}

	Scene page(Scene const& child, int step)
	{
		Recorder rec;
		rec.draw({{0, 0, 64, 56}, {0x80303030}});
		rec.place(child, {step * 2., 3}, Rect{0, 0, 67, 27});
		return take(std::move(rec).finish());
	}

	Image quadrants(int height, int padding = 0)
	{
		auto pixels = std::make_shared<std::uint32_t[]>(8 * height);
		for (int y = 0; y < height; ++y)
		{
			auto row = pixels.get() + y * 8;
			std::fill_n(row, 4, y < height / 2 ? 0xffff0000u : 0xff0000ffu);
			std::fill_n(row + 4, 4, y < height / 2 ? 0xff00ff00u : 0x80808000u);
			for (int x = 0; x < 8; ++x)
				if (x < padding || x >= 8 - padding || y < padding || y >= height - padding) row[x] = 0;
		}
		auto buffer = take(Buffer::map({8, height}, 8, std::move(pixels), 8 * height));
		auto bytes = take(png(buffer));
		return take(Image::decode(std::as_bytes(std::span(bytes))));
	}

	enum class MaskForm
	{
		direct,
		wrapped,
		reference
	};

	Scene masked_icon(Image const& image, MaskForm form)
	{
		constexpr Point offset{3.25, -2.5};
		auto source_at = form == MaskForm::wrapped ? Point{5.5, -3.25} : Point{};
		auto mask_at = form == MaskForm::wrapped ? Point{-4.25, 6.5} : Point{};
		double height = 40. * image.height() / image.width();
		Recorder source, stencil;
		source.draw(Picture{image, {-source_at.x, (40 - height) / 2 - source_at.y, 40, height}});
		Rect circle{-offset.x - mask_at.x, -offset.y - mask_at.y, 40, 40};
		stencil.draw(Shape{circle, {0xff000000}, 20});
		// A second draw changes color but not alpha inside the opaque center.
		// This stencil cannot be forwarded as a single circle, even through placements.
		if (form == MaskForm::reference) stencil.draw(Shape{circle.expand(-16), {0xffffffff}});
		auto mount = [&](Recorder leaf, Point at)
		{
			auto scene = take(std::move(leaf).finish());
			if (form != MaskForm::wrapped) return scene;
			Recorder inner, outer;
			inner.place(scene, {1.5, -2.25});
			outer.place(take(std::move(inner).finish()), {at.x - 1.5, at.y + 2.25});
			return take(std::move(outer).finish());
		};
		Recorder icon;
		icon.masked(mount(std::move(source), source_at), mount(std::move(stencil), mask_at), offset);
		return take(std::move(icon).finish());
	}

	void check_pixels(Buffer const& actual, Buffer const& expected)
	{
		auto pixels = actual.pixels();
		REQUIRE(pixels.size() == expected.pixels().size());
		auto [got, want] = std::ranges::mismatch(pixels, expected.pixels());
		if (got == pixels.end()) return;
		auto index = got - pixels.begin();
		INFO("first differing pixel: " << index % size.width << ", " << index / size.width);
		CHECK(*got == *want);
	}

	void check_repaired_edges(Buffer const& actual, std::span<std::uint32_t const> expected, Damage const& repairs)
	{
		auto pixels = actual.pixels();
		REQUIRE(pixels.size() == expected.size());
		for (std::size_t i = 0; i < pixels.size(); ++i)
		{
			if (pixels[i] == expected[i]) continue;
			int x = int(i % size.width), y = int(i / size.width);
			INFO("repaired pixel: " << x << ", " << y << ", got " << pixels[i] << ", expected " << expected[i]);
			// Clipping a curve can round its coverage by one byte level.
			// Keep untouched pixels, interiors and the clear exterior exact.
			REQUIRE(std::ranges::any_of(
				repairs.boxes(), [=](auto box) { return x >= box.x1 && x < box.x2 && y >= box.y1 && y < box.y2; }));
			auto alpha = expected[i] >> 24;
			REQUIRE(alpha > 0);
			REQUIRE(alpha < 255);
			bool edge = false;
			for (int row = std::max(0, y - 1); row <= std::min(int(size.height) - 1, y + 1); ++row)
				for (int col = std::max(0, x - 1); col <= std::min(int(size.width) - 1, x + 1); ++col)
					edge |= expected[row * size.width + col] == 0;
			REQUIRE(edge);
			for (int shift : {0, 8, 16, 24})
				REQUIRE(std::abs(int(pixels[i] >> shift & 255) - int(expected[i] >> shift & 255)) <= 1);
		}
	}

	void check_mask_repair(Executor& pool, double scale, Scene const& scene, Buffer const& expected)
	{
		// Expose strips across the mask and viewport without invalidating the whole icon.
		auto covered = Recorder::editing(*scene);
		covered.draw(Shape{{16, 33, 68, 3}, {0xffffffff}});
		covered.draw(Shape{{33, 16, 3, 48}, {0xffffffff}});
		auto prior = take(std::move(covered).finish());
		Output target(size, scale);
		auto first = draw(pool, target.prepare(allocate(), {}), prior);
		REQUIRE(target.present(first, attach));
		Graph graph;
		auto pass = take(target.prepare(std::move(first).release(), {}));
		auto product = graph.produce([&](Team& team) { return std::move(pass).render(team, prior, scene); });
		auto repaired = take(test::run(pool, std::move(graph), product).second.get());
		std::int64_t submitted{};
		REQUIRE(target.present(repaired,
			[&](Buffer const& buffer, Damage const& changes) noexcept
			{
				check_repaired_edges(buffer, expected.pixels(), changes);
				submitted = area(changes);
				return true;
			}));
		CHECK(submitted > 0);
		CHECK(submitted < 40 * 40);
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
		check_repaired_edges(second.buffer(), reference, patch);
	}
}

TEST_CASE("rounded insets reuse just the four corners and keep the joins on partial repair")
{
	Executor pool(3);
	for (double scale : {1., 1.2, 1.25})
	{
		CAPTURE(scale);
		Output target(size, scale);
		for (double phase : {.125, .625, .125})
		{
			CAPTURE(phase);
			Recorder rec;
			for (int row : {0, 48})
				rec.inner_shadow({{(4 + phase) / scale, (row + 3 + phase) / scale, 89, 32}, {0xa8006a03}, 7, 3, 12});
			auto scene = take(std::move(rec).finish());
			auto pair = draw(pool, target.prepare(allocate(), Damage(size)), scene);
			auto pixels = pair.buffer().pixels();
			// The first pair draws directly then builds the second. A warm
			// return at the first phase should not allocate another copy.
			int peak = 0;
			for (int i = 0; i < 48 * size.width; ++i)
				for (int shift : {0, 8, 16, 24})
					peak = std::max(peak,
						std::abs(int(pixels[i] >> shift & 255) - int(pixels[i + 48 * size.width] >> shift & 255)));
			CHECK(peak <= 1);
			REQUIRE(target.present(pair, attach));
			CHECK(target.layer_bytes() > 0);
			CHECK(target.layer_bytes() <= 2 * 34 * 34 * 4);
			auto warm = draw(pool, target.prepare(allocate(), Damage(size)), scene);
			REQUIRE(target.present(warm, attach));
			std::vector expected(warm.buffer().pixels().begin(), warm.buffer().pixels().end());
			Damage patch;
			patch.include({7, 53, 25, 24});
			patch.include({75, 72, 48, 23});
			auto repaired = draw(pool, target.prepare(std::move(warm).release(), patch), scene);
			check_repaired_edges(repaired.buffer(), expected, patch);
		}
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

TEST_CASE("a changed digit repairs its glyph ink without repainting a stable prefix")
{
	std::array faces{take(Face::open("assets/poe2/overlay/Fontin-SmallCaps.ttf"))};
	auto line = [&](char const* value, double x, Color color)
	{
		Recorder rec;
		rec.draw(Shape{{0, 0, 128, 96}, {0xff112233}});
		TextInk style{0xffafafaf};
		style.append(12, 14, color);
		rec.draw(Label{take(shape(value, {faces, 14.4})), {x, 6.25}, std::move(style)});
		return take(std::move(rec).finish());
	};
	auto original = line("Item Level: 80", 0.5, {0xffffffff});
	auto changed = line("Item Level: 81", 0.5, {0xffffffff});
	auto recolored = line("Item Level: 81", 0.5, {0xff9999ff});
	auto moved = line("Item Level: 81", 2.5, {0xff9999ff});
	Executor pool(3);
	for (double scale : {1., 1.2})
	{
		Output target(size, scale);
		auto buffer = allocate();
		Scene prior;
		std::int64_t digitDamage{};
		for (auto scene : {original, changed, recolored, moved, original})
		{
			Graph graph;
			auto pass = take(target.prepare(std::move(buffer), {}));
			auto product = graph.produce([&](Team& team) { return std::move(pass).render(team, prior, scene); });
			auto repaired = take(test::run(pool, std::move(graph), product).second.get());
			Output fresh(size, scale);
			auto full = draw(pool, fresh.prepare(allocate(), {}), scene);
			REQUIRE(std::ranges::equal(repaired.buffer().pixels(), full.buffer().pixels()));
			std::int64_t submitted{};
			REQUIRE(target.present(repaired,
				[&](Buffer const&, Damage const& changes) noexcept
				{
					submitted = area(changes);
					return true;
				}));
			CHECK(submitted > 0);
			if (scene == changed) digitDamage = submitted;
			if (scene == recolored) CHECK(digitDamage == submitted);
			if (scene == moved) CHECK(digitDamage < submitted);
			buffer = std::move(repaired).release();
			prior = scene;
		}
	}
}

TEST_CASE("a replay link skips only identity mounts and keeps the original child alive")
{
	auto first = [](Scene const& scene) -> Placement const&
	{
		return std::get<Placement>(scene->ops().front());
	};
	// Even cheap opaque ink must keep its placement in case admission changes.
	auto opaque = wrap(tile());
	auto chain = wrap(opaque, 7);
	auto root = wrap(chain);
	CHECK(first(root).child() == chain);
	CHECK(&first(root).replay_target() == opaque.get());
	auto copy = take(Recorder::editing(*root).finish());
	CHECK(first(root) == first(copy));
	root.reset();
	chain.reset();
	auto expected = opaque.get();
	opaque.reset();
	CHECK(&first(copy).replay_target() == expected);

	auto content = tile();
	Recorder shifted, clipped, faded, masked, siblings;
	shifted.place(copy, {0.25, 1.5});
	clipped.place(copy, {}, Rect{1, 3, 20, 21});
	faded.place(copy, {}, {}, .48);
	masked.masked(copy, content, {1, 1});
	siblings.place(copy);
	siblings.place(copy, {10, 10});
	Executor pool(2);
	for (auto* recorder : {&shifted, &clipped, &faded, &masked, &siblings})
	{
		auto barrier = take(std::move(*recorder).finish());
		auto deep = wrap(barrier, 3);
		CHECK(&first(deep).replay_target() == barrier.get());
		Output output(size, 1.2);
		auto actual = draw(pool, output.prepare(allocate(), {}), deep);
		auto reference = draw(pool, output.prepare(allocate(), {}), barrier);
		CHECK(std::ranges::equal(actual.buffer().pixels(), reference.buffer().pixels()));
	}
}

TEST_CASE("shared replay links repair three backing ages against the last accepted scene")
{
	Executor pool(3);
	auto card = wrap(tile(), 4);
	for (double scale : {1., 1.2, 1.25})
	{
		Output target(size, scale);
		Buffer buffers[]{allocate(), allocate(), allocate()};
		Scene prior;
		for (int n = 0; n < 21; ++n)
		{
			Recorder group;
			group.place(card, {n % 7 + .5, 4.25}, Rect{0, 0, 24. + n % 4, 28.5}, n % 3 ? 1. : .625);
			auto shared = wrap(take(std::move(group).finish()), 2);
			Recorder row;
			row.place(shared, {7.125, 9});
			row.place(shared, {50.375, 45});
			auto scene = wrap(take(std::move(row).finish()), 5);
			auto& slot = buffers[n % 3];
			auto pass = take(target.prepare(std::move(slot), {}));
			Graph graph;
			auto root = graph.produce([&](Team& team) { return std::move(pass).render(team, prior, scene); });
			auto frame = take(test::run(pool, std::move(graph), root).second.get());
			Output full(size, scale);
			auto reference = draw(pool, full.prepare(allocate(), {}), scene);
			REQUIRE(std::ranges::equal(reference.buffer().pixels(), frame.buffer().pixels()));
			bool accept = n % 5 != 3;
			auto presented = target.present(frame,
				[&](Buffer const&, Damage const& changes) noexcept
				{
					if (prior)
					{
						CHECK(area(changes) > 0);
						CHECK(area(changes) < size.width * size.height);
					}
					return accept;
				});
			REQUIRE(presented == accept);
			slot = std::move(frame).release();
			if (presented) prior = std::move(scene);
		}
	}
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

TEST_CASE("bitmap circle masks preserve fitted ink, viewport coverage and group opacity on repair")
{
	Executor pool(3);
	auto square = quadrants(8);
	auto wide = quadrants(4);
	for (double scale : {1., 1.2})
	{
		CAPTURE(scale);
		auto full = [&](Scene scene)
		{
			Output fresh(size, scale);
			return draw(pool, fresh.prepare(allocate(), {}), std::move(scene));
		};
		auto check = [&](Image const& image, Point at, std::optional<Rect> viewport = {}, bool overlap = false)
		{
			CAPTURE(image.height());
			CAPTURE(viewport.has_value());
			CAPTURE(overlap);
			auto compose = [&](MaskForm form)
			{
				auto icon = masked_icon(image, form);
				Recorder page;
				if (overlap)
				{
					Recorder group;
					group.place(icon);
					group.place(icon, {20, 0});
					page.place(take(std::move(group).finish()), at, viewport, 0.5);
				}
				else page.place(icon, at, viewport);
				return take(std::move(page).finish());
			};
			auto reference = full(compose(MaskForm::reference));
			for (auto form : {MaskForm::direct, MaskForm::wrapped, MaskForm::reference})
			{
				CAPTURE(form);
				auto scene = compose(form);
				if (form != MaskForm::reference) check_pixels(full(scene).buffer(), reference.buffer());
				check_mask_repair(pool, scale, scene, reference.buffer());
			}
			return std::move(reference).release();
		};
		auto pixel = [scale](Buffer const& frame, int x, int y)
		{
			return frame.pixels()[int(y * scale) * size.width + int(x * scale)];
		};

		auto icon = check(square, {20, 20});
		CHECK(pixel(icon, 22, 22) == 0);
		CHECK(pixel(icon, 30, 32) == 0xffff0000u);
		CHECK(pixel(icon, 50, 32) == 0xff00ff00u);
		CHECK(pixel(icon, 30, 48) == 0xff0000ffu);
		CHECK(pixel(icon, 50, 48) == 0x80808000u);
		check(square, {20.25, 20.5});
		check(quadrants(8, 2), {20.25, 20.5});

		auto cropped = check(square, {20.25, 20.5}, Rect{24.25, 24.5, 31.5, 30.75});
		CHECK(pixel(cropped, 23, 34) == 0);
		CHECK(pixel(cropped, 56, 34) == 0);
		CHECK(pixel(cropped, 34, 23) == 0);
		CHECK(pixel(cropped, 34, 56) == 0);
		if (scale == 1.)
		{
			// Only the viewport cuts these opaque pixels. Allow one level for 8-bit coverage rounding.
			auto alpha = [&](int x, int y)
			{
				return int(pixel(cropped, x, y) >> 24);
			};
			CHECK(std::abs(alpha(24, 34) - 191) <= 1);
			CHECK(std::abs(alpha(55, 34) - 191) <= 1);
			CHECK(std::abs(alpha(34, 24) - 128) <= 1);
			CHECK(std::abs(alpha(34, 55) - 64) <= 1);
		}

		auto fitted = check(wide, {20.25, 20.5});
		CHECK(pixel(fitted, 40, 26) == 0);
		CHECK(pixel(fitted, 40, 54) == 0);
		CHECK(pixel(fitted, 20, 31) == 0);
		CHECK(pixel(fitted, 24, 34) == 0xffff0000u);

		auto pair = check(square, {20, 20}, {}, true);
		CHECK(pixel(pair, 30, 32) == 0x80800000u);
		CHECK(pixel(pair, 50, 32) == 0x80800000u);
		CHECK(pixel(pair, 70, 32) == 0x80008000u);
	}
}

TEST_CASE("authored crop, not the repair scissor, decides which circle occurrences need a layer")
{
	Executor pool(3);
	for (bool inset : {false, true})
		for (bool cropped : {false, true})
		{
			auto icon = masked_icon(quadrants(8, inset ? 2 : 0), MaskForm::wrapped);
			auto phase = inset ? 0.25 : 0.;
			Recorder page;
			page.place(icon, {4 + phase, 4});
			page.place(icon, {4 + phase, 4}, cropped ? std::optional(Rect{8.5, 4, 32, 34}) : std::nullopt);
			auto scene = take(std::move(page).finish());
			Output surface(size);
			Graph graph;
			auto output = take(surface.prepare(allocate(), {})).encode(graph, scene);
			auto [receipt, future] = test::run(pool, std::move(graph), output);
			auto frame = take(future.get());
			REQUIRE(surface.present(frame, attach));
			CHECK(receipt.live_products == (cropped ? 3 : 1));
			if (cropped) CHECK(surface.layer_bytes() > 0);
		}
}

TEST_CASE("circle stamps share decoded artwork across mounts only after accepted repeated demand")
{
	Executor pool(3);
	auto image = quadrants(8);
	auto other = quadrants(8, 2);
	auto compose = [&](bool reference)
	{
		Recorder page;
		page.place(masked_icon(image, reference ? MaskForm::reference : MaskForm::direct), {2, 4});
		page.place(masked_icon(image, reference ? MaskForm::reference : MaskForm::wrapped), {44, 4});
		page.place(masked_icon(other, reference ? MaskForm::reference : MaskForm::direct), {86, 4});
		return take(std::move(page).finish());
	};
	Output surface(size), isolated(size);
	auto expected = draw(pool, isolated.prepare(allocate(), {}), compose(true));
	auto scene = compose(false);
	for (bool accept : {false, true, true})
	{
		auto candidate = draw(pool, surface.prepare(allocate(), Damage(size)), scene);
		check_pixels(candidate.buffer(), expected.buffer());
		CHECK(surface.present(candidate, [=](Buffer const&, Damage const&) noexcept { return accept; }) == accept);
		CHECK(surface.layer_bytes() == (accept ? 40 * 40 * 4 : 0));
	}
}

TEST_CASE("pixel generations follow immutable storage rather than a scene or a recycled address")
{
	auto image = quadrants(8);
	auto copy = take(image.resample(8, 8));
	auto resized = take(image.resample(4, 4));
	auto decoded_again = quadrants(8);
	REQUIRE(image.generation() != 0);
	CHECK(copy.generation() == image.generation());
	CHECK(resized.generation() != image.generation());
	CHECK(decoded_again.generation() != image.generation());

	Executor pool(3);
	Output surface(size), isolated(size);
	auto render = [&](Image const& source, bool repeat)
	{
		auto compose = [&](bool reference)
		{
			Recorder page;
			page.place(masked_icon(source, reference ? MaskForm::reference : MaskForm::direct), {2, 4});
			if (repeat) page.place(masked_icon(source, reference ? MaskForm::reference : MaskForm::wrapped), {44, 4});
			return take(std::move(page).finish());
		};
		auto candidate = draw(pool, surface.prepare(allocate(), Damage(size)), compose(false));
		auto expected = draw(pool, isolated.prepare(allocate(), Damage(size)), compose(true));
		check_pixels(candidate.buffer(), expected.buffer());
		REQUIRE(surface.present(candidate, attach));
		CHECK(surface.layer_bytes() == 40 * 40 * 4);
	};
	render(image, true);
	render(copy, false);
	render(quadrants(8, 2), false);
}

TEST_CASE("dense opaque repetitions share one producer and a covering suffix eliminates hidden reads")
{
	Executor pool(3);
	Recorder tile;
	tile.draw({{0, 0, 24, 20}, {0xff004488}});
	for (int i = 0; i < 20; ++i) tile.draw({{double(i), 1, 1, 10}, {0xff33aaaa}});
	auto repeated = take(std::move(tile).finish());
	for (bool cover : {false, true})
	{
		Recorder page;
		for (int i = 0; i < 4; ++i) page.place(repeated, {double(30 * i), 8});
		if (cover) page.draw({{0, 0, 128, 96}, {0xffabcdef}});
		Output surface(size);
		Graph graph;
		auto output = take(surface.prepare(allocate(), {})).encode(graph, take(std::move(page).finish()));
		auto [receipt, future] = test::run(pool, std::move(graph), output);
		auto frame = take(future.get());
		CHECK(receipt.live_products == (cover ? 1 : 2));
		for (int i = 0; i < 4; ++i)
			CHECK(frame.buffer().pixels()[9 * size.width + 30 * i + 3] == (cover ? 0xffabcdef : 0xff33aaaa));
	}
}

TEST_CASE("disjoint repair scissors do not turn one primitive into several consumers")
{
	Executor pool(2);
	Recorder tile;
	tile.draw({{4, 4, 32, 24}, {0xffffffff}, 6});
	auto scene = take(std::move(tile).finish());
	Output surface(size);
	auto frame = draw(pool, surface.prepare(allocate(), {}), scene);
	REQUIRE(surface.present(frame, attach));
	Damage damage;
	damage.include({4, 4, 8, 8});
	damage.include({20, 4, 8, 8});
	auto partial = draw(pool, surface.prepare(std::move(frame).release(), damage), scene);
	REQUIRE(surface.present(partial, attach));
	CHECK(surface.layer_bytes() == 0);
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

TEST_CASE("a stamp and its allocation agree at a fractional display scale")
{
	constexpr double scale = 1.2;
	Executor pool(3);
	for (double phase : {0., .25})
	{
		// The second bottom is 50.00000000000001 in device coordinates
		// at phase zero. A genuine quarter pixel still needs another row.
		Recorder page;
		for (int top : {4, 30, 55})
			page.draw({{4 / scale, (top + phase) / scale, 20 / scale, 20 / scale}, {0xbf336699}, 5});
		Output output(size, scale);
		auto candidate = draw(pool, output.prepare(allocate(), Damage(size)), take(std::move(page).finish()));
		REQUIRE(output.present(candidate, attach));
		CHECK(output.layer_bytes() == 20u * (phase ? 21u : 20u) * 4u);

		// The first copy draws directly, the others build and reuse the sample.
		auto pixels = candidate.buffer().pixels();
		int peak = 0;
		for (int top : {30, 55})
			for (int y = 0; y <= 20; ++y)
				for (int x = 4; x < 24; ++x)
				{
					auto a = pixels[(4 + y) * size.width + x];
					auto b = pixels[(top + y) * size.width + x];
					for (int shift : {0, 8, 16, 24})
						peak = std::max(peak, std::abs(int(a >> shift & 255) - int(b >> shift & 255)));
				}
		CHECK(peak <= 1);
	}
}

TEST_CASE("a returning primitive can share a hash bucket without displacing its neighbour")
{
	Executor pool(3);
	Output output(size);
	// These distinct translucent shapes both start in bucket 59. Different
	// sizes make an accidental second copy visible in residency accounting.
	auto submit = [&](int first, int second, bool accept = true)
	{
		Recorder page;
		for (int i = 0; i < first; ++i) page.draw({{4. + i * 24, 4, 12, 12}, {0x80616161}, 4});
		for (int i = 0; i < second; ++i) page.draw({{4. + i * 24, 24, 16, 12}, {0x80000000}, 4});
		auto scene = take(std::move(page).finish());
		auto candidate = draw(pool, output.prepare(allocate(), Damage(size)), scene);
		auto pixels = candidate.buffer().pixels();
		if (first) CHECK(pixels[10 * size.width + 10] == 0x80313131);
		if (second) CHECK(pixels[30 * size.width + 10] == 0x80000000);
		REQUIRE(output.present(candidate, [=](Buffer const&, Damage const&) noexcept { return accept; }) == accept);
	};
	submit(2, 0);
	CHECK(output.layer_bytes() == 12 * 12 * 4);
	submit(1, 2, false);
	CHECK(output.layer_bytes() == 12 * 12 * 4);
	submit(1, 2);
	CHECK(output.layer_bytes() == (12 + 16) * 12 * 4);
	// The displaced key alone appears before anything confirms reuse.
	submit(0, 5);
	CHECK(output.layer_bytes() == (12 + 16) * 12 * 4);
}

TEST_CASE("first producer arithmetic noise cannot change a resident primitive")
{
	Executor pool(2);
	constexpr double scale = 1.2;
	auto replay = [&](double noise)
	{
		Output output(size, scale);
		Recorder warm;
		for (int x : {6, 42}) warm.draw({{x / scale + noise, 12.8 / scale + noise, 21, 21}, {0xe2557711}, 10.5});
		auto seed = draw(pool, output.prepare(allocate(), Damage(size)), take(std::move(warm).finish()));
		REQUIRE(output.present(seed, attach));
		REQUIRE(output.layer_bytes() > 0);
		Recorder read;
		read.draw({{65, 12.8 / scale, 21, 21}, {0xe2557711}, 10.5});
		auto hit = draw(pool, output.prepare(allocate(), Damage(size)), take(std::move(read).finish()));
		return std::move(hit).release();
	};
	check_pixels(replay(-0x1p-30), replay(0x1p-30));
}

TEST_CASE("only presented cold demand anticipates a pair, and warm reuse earns residency")
{
	Executor pool(4);
	for (bool accept : {false, true})
	{
		Output output(size);
		auto frame = [&](bool train, bool present)
		{
			Recorder page;
			// The first pairs consume the initial allowance. The final
			// pair alone moves to a different fractional phase next frame.
			for (unsigned i = train ? 0 : 11; i < 12; ++i)
				for (int j = 0; j < 2; ++j)
				{
					double phase = (i + (train ? 0 : 13)) / 128.;
					page.draw({{4. + 24 * j + phase, 1. + i * 7, 14, 6}, {0x90881122}, 2, 0, DrawSite::mounted(91, i)});
				}
			auto result = draw(pool, output.prepare(allocate(), Damage(size)), take(std::move(page).finish()));
			CHECK(output.present(result, [=](Buffer const&, Damage const&) noexcept { return present; }) == present);
		};
		frame(true, accept);
		auto initial = output.layer_bytes();
		frame(false, true);
		if (accept) CHECK(output.layer_bytes() == initial);
		else CHECK(output.layer_bytes() > initial);
		frame(false, true);
		CHECK(output.layer_bytes() > initial);
	}
}

TEST_CASE("prediction confidence falls only on a presented miss and recovers after consecutive pairs")
{
	Executor pool(4);
	for (bool accepted : {false, true})
		for (unsigned repeats : {1u, 2u})
		{
			Output output(size);
			auto frame = [&](unsigned step, unsigned copies, bool present = true)
			{
				Recorder page;
				// Exhaust cold admissions at fresh phases except on the probe.
				// It can earn a resident sample only if it was not predicted.
				for (unsigned i = step == 1 ? 11 : 0; i < 12; ++i)
					for (unsigned j = 0; j < (i == 11 ? copies : 2); ++j)
					{
						double phase = (i + 13 * step) / 128.;
						page.draw(
							{{4. + 24 * j + phase, 1. + i * 7, 14, 6}, {0x90881122}, 2, 0, DrawSite::mounted(91, i)});
					}
				auto result = draw(pool, output.prepare(allocate(), Damage(size)), take(std::move(page).finish()));
				CHECK(
					output.present(result, [=](Buffer const&, Damage const&) noexcept { return present; }) == present);
			};
			CAPTURE(accepted);
			CAPTURE(repeats);
			frame(0, 2);
			frame(2, 1, accepted);
			frame(3, 2);
			frame(4, 1, accepted);
			frame(5, 2);
			if (repeats == 2) frame(6, 2);
			auto before = output.layer_bytes();
			frame(1, 2);
			CHECK((output.layer_bytes() > before) == (accepted && repeats == 1));
		}
}

TEST_CASE("a paint site predicts work, never color, phase or presentation")
{
	auto site = DrawSite::mounted(91, 4);
	auto other = DrawSite::mounted(92, 4);
	CHECK(site.token != other.token);
	CHECK(site.token != DrawSite::mounted(91, 5).token);
	Shape ink{{0, 0, 11, 11}, {0xff005566}, 4, 0, site};
	auto identical = ink;
	identical.site = other;
	CHECK(ink == identical);

	Executor serial(1), parallel(4);
	Output target(size);
	for (int step = 0; step < 6; ++step)
	{
		Recorder page;
		// Repeated pairs consume the initial resident allowance. Subsequent
		// requests have changing phase and may no longer have a second use.
		for (unsigned i = 0; i < 12; ++i)
		{
			auto phase = (i + step * 13) / 128.;
			auto token = DrawSite::mounted(91, i);
			Color color{step == 3 ? 0x908812ccu : 0x90881122u};
			if (i == 8 && step == 1) page.draw({{1, 89, 8, 6}, {0xff0000ff}, 2});
			for (int j = 0; j < (i >= 6 && step == 2 ? 1 : 2); ++j)
				page.draw({{4. + 24 * j + phase, 1. + i * 7, 14, 6}, color, 2, 0, token});
		}
		auto scene = take(std::move(page).finish());
		Output reference(size);
		auto direct = draw(serial, reference.prepare(allocate(), Damage(size)), scene);
		auto result = draw(parallel, target.prepare(allocate(), Damage(size)), scene);
		auto a = direct.buffer().pixels();
		auto b = result.buffer().pixels();
		int peak = 0;
		for (std::size_t i = 0; i < a.size(); ++i)
			for (int shift : {0, 8, 16, 24})
				peak = std::max(peak, std::abs(int(a[i] >> shift & 255) - int(b[i] >> shift & 255)));
		CHECK(peak <= 1);
		auto bytes = target.layer_bytes();
		bool accept = step != 1 && step != 3;
		CHECK(target.present(result, [=](Buffer const&, Damage const&) noexcept { return accept; }) == accept);
		if (!accept) CHECK(target.layer_bytes() == bytes);
		if (step == 4) target.clear_layers();
	}
}

TEST_CASE("frame-local sources cross batch boundaries without entering presented history")
{
	Executor serial(1), parallel(4);
	Recorder page;
	// Many phases, each with two consumers before any hot bank hits. Mix
	// coverage and premultiplied sources in the batch containing geometry.
	for (int column = 0; column < 2; ++column)
		for (int row = 0; row < 12; ++row)
		{
			double x = 2 + 16 * column + row / 16.;
			double y = 1 + row * 7.;
			page.draw({{x, y, 10, 5}, {0xff6677aa}, 2});
			page.draw({{x, y, 10, 5}, {0x88991155}, 2, 1});
		}
	// Cross Blend2D's implicit 10240-command flush. The last batch
	// contains only boxes and blits, including newly prepared bitmaps.
	for (int i = 0; i < 11000; ++i) page.draw({{120, 90, 1, 1}, {0x44010101}});
	auto image = take(Image::open(TEST_ART "/warframe/platinum.png"));
	for (int column = 0; column < 3; ++column)
		for (int row = 0; row < 6; ++row) page.draw(Picture{image, {42 + 24. * column, 14. * row, 12. + row, 12}});
	auto scene = take(std::move(page).finish());
	Output direct(size), surface(size);
	for (bool accept : {false, true, true})
	{
		auto reference = draw(serial, direct.prepare(allocate(), Damage(size)), scene);
		auto candidate = draw(parallel, surface.prepare(allocate(), Damage(size)), scene);
		auto pixels = candidate.buffer().pixels();
		auto expected = reference.buffer().pixels();
		int largest{};
		for (std::size_t i = 0; i < pixels.size(); ++i)
			for (int shift : {0, 8, 16, 24})
				largest = std::max(largest, std::abs(int(pixels[i] >> shift & 255) - int(expected[i] >> shift & 255)));
		CHECK(largest <= 1);
		auto present = [=](Buffer const&, Damage const&) noexcept
		{
			return accept;
		};
		CHECK(direct.present(reference, present) == accept);
		CHECK(surface.present(candidate, present) == accept);
		CHECK(surface.layer_bytes() == direct.layer_bytes());
	}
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
	unsigned depth = 0;
	SUBCASE("direct placement") {}
	SUBCASE("behind replay links")
	{
		depth = 8;
	}
	auto dense = [depth](Color color)
	{
		Recorder rec;
		rec.draw({{0, 0, 48, 24}, color});
		for (int i = 0; i < 8; ++i) rec.draw({{2. + i * 5, 2, 4, 20}, {0xff20ff20}, 1});
		return wrap(take(std::move(rec).finish()), depth);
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

TEST_CASE("fragmented replay selects painter ranges inside each translated and clipped occurrence")
{
	Executor pool(3);
	auto scene = [](bool changed)
	{
		Recorder stripes;
		for (int i = 0; i < 96; ++i)
			stripes.draw(Shape{{double(i), 0, 1, 8}, {changed && i % 3 == 0 ? 0xff00ff00u : 0xffff0000u}});
		stripes.draw(Shape{{3, 1, 90, 6}, {0x660000ff}});
		stripes.draw(Shape{{15, 0, 3, 8}, {0xffffffff}});
		auto list = take(std::move(stripes).finish());
		Recorder page;
		page.place(list, {8, 4}, Rect{9, 4, 86, 8});
		page.place(list, {18, 22}, Rect{20, 22, 86, 8});
		return take(std::move(page).finish());
	};
	Output output(size), reference(size);
	auto before = scene(false), after = scene(true);
	auto initial = draw(pool, output.prepare(allocate(), {}), before);
	REQUIRE(output.present(initial, attach));
	auto pass = take(output.prepare(std::move(initial).release(), {}));
	Graph graph;
	auto product = graph.produce([&](Team& team) { return std::move(pass).render(team, before, after); });
	auto repaired = take(test::run(pool, std::move(graph), product).second.get());
	auto full = draw(pool, reference.prepare(allocate(), {}), after);
	check_pixels(repaired.buffer(), full.buffer());
	std::size_t boxes{};
	REQUIRE(output.present(repaired,
		[&](Buffer const&, Damage const& damage) noexcept
		{
			boxes = damage.boxes().size();
			return true;
		}));
	CHECK(boxes >= 32);
}
