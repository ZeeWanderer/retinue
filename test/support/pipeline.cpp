#include <algorithm>
#include <cstdint>
#include <expected>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <benchmark/benchmark.h>

import retinue.layout;
import retinue.raster;
import retinue.compute;

namespace
{
	using namespace retinue;
	using namespace retinue::compute;

	// Include the handoff to the real executor in every arm. A fresh graph
	// owns all the borrowed inputs until its root publishes a result.
	template <class T>
	Result<T> resolve(Executor& pool, Graph graph, Product<T> root)
	{
		std::promise<Result<T>> result;
		auto future = result.get_future();
		auto task = std::move(graph).submit(pool, root,
			[sink = std::move(result)](Result<T> value) mutable noexcept { sink.set_value(std::move(value)); });
		if (!task) return std::unexpected(task.error());
		return future.get();
	}

	template <bool Label, bool Nested>
	struct Cell : ui::View
	{
		unsigned id;
		unsigned* visits;

		Cell(unsigned id, unsigned& visits) : id(id), visits(&visits) {}
		bool operator==(Cell const&) const = default;

		auto body() const
		{
			++*visits;
			auto content = [&]
			{
				if constexpr (Label) return ui::Text("Test item " + std::to_string(id)).font(14);
				else return ui::Rectangle{}.fill({0xff123456});
			};
			auto face = content().frame({.width = 128, .height = 32});
			if constexpr (Nested)
				return face
				    .overlay(ui::Alignment::topTrailing)(
						ui::Circle{}.fill({0xff4080ff}).frame({.width = 8, .height = 8}))
				    .background()(ui::Rectangle{}.fill({0xff121212}))
				    .wrap(ui::Handler{{1, id}});
			else return face.wrap(ui::Handler{{1, id}});
		}
	};

	// Both offsets are inside a row. The live interval has the same size;
	// only the number of distinct rows that enter it changes.
	template <bool Label, bool Nested = false>
	void grid(benchmark::State& state)
	{
		Executor pool(2);
		auto face = paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf");
		if (!face) return state.SkipWithError("run from the project root with the bundled font");
		ui::Fonts fonts =
			std::make_shared<std::vector<std::vector<paint::Face>>>(std::vector<std::vector<paint::Face>>{{*face}});
		auto items = std::make_shared<std::vector<unsigned>>();
		for (unsigned i = 0; i < 1024; ++i) items->push_back(i);
		ui::Observable offset(0.);
		unsigned builds{}, visits{};
		ui::GridLayout style{.viewport = {1032, 512}, .minimum_cell = {128, 32}};
		auto tree = ui::LazyVGrid(
			style, offset, ui::Collection<unsigned>(items), [](unsigned id) { return id; },
			[&](auto item)
			{
				++builds;
				return Cell<Label, Nested>(item, visits);
			}).mount();
		ui::Layout prior;
		auto step = [&](unsigned row, double fraction)
		{
			offset.set(row * 32. + fraction);
			auto ir = tree.update();
			if (!ir) return false;
			Graph graph;
			auto target = ui::arrange(graph, *ir, {1032, 512}, fonts, std::move(prior));
			auto next = resolve(pool, std::move(graph), target);
			if (!next) return false;
			prior = std::move(*next);
			return true;
		};
		const auto stride = unsigned(state.range(0));
		constexpr unsigned first = 24;
		for (auto row : {first, first + stride, first})
		{
			if (!step(row, 2.) || prior->hit({4, 6}) != ui::Action{1, 8 * row})
				return state.SkipWithError("incorrect leading grid action");
		}
		builds = visits = 0;
		bool alternate = true;
		for (auto _ : state)
		{
			if (!step(alternate ? first + stride : first, alternate ? 3. : 2.))
				return state.SkipWithError("mounted grid layout");
			alternate = !alternate;
		}
		state.counters["builders/frame"] = benchmark::Counter(builds, benchmark::Counter::kAvgIterations);
		state.counters["bodies/frame"] = benchmark::Counter(visits, benchmark::Counter::kAvgIterations);
	}

	BENCHMARK_TEMPLATE(grid, false)->ArgName("rows")->Arg(0)->Arg(1)->Arg(24)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_TEMPLATE(grid, true)->ArgName("rows")->Arg(0)->Arg(1)->Arg(24)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_TEMPLATE(grid, true, true)
		->ArgName("rows")
		->Arg(0)
		->Arg(1)
		->Arg(24)
		->UseRealTime()
		->MeasureProcessCPUTime();

	enum class Ink
	{
		solid,
		rings
	};

	Result<paint::Scene> tile(Ink ink)
	{
		paint::Recorder child;
		child.draw({{0, 0, 128, 128}, {0xff202020}});
		for (unsigned i = 0; i < 96; ++i)
		{
			auto x = 5. + i % 12 * 10;
			auto y = 5. + i / 12 * 15;
			auto ring = ink == Ink::rings;
			child.draw({{x, y, 8, 8}, {0x90ffffff}, ring ? 4. : 0., ring ? 1. : 0.});
		}
		auto content = std::move(child).finish();
		if (!content) return std::unexpected(content.error());
		paint::Recorder page;
		page.place(*content);
		return std::move(page).finish();
	}

	bool present(
		Executor& pool, paint::Output& output, paint::Buffer& slot, paint::Extent size, paint::Scene const& input)
	{
		auto pass = output.prepare(std::move(slot), paint::Damage(size));
		if (!pass) return false;
		Graph graph;
		auto target = std::move(*pass).encode(graph, input);
		auto image = resolve(pool, std::move(graph), target);
		if (!image || !output.present(*image, [](auto&, auto&) noexcept { return true; })) return false;
		slot = std::move(*image).release();
		return true;
	}

	bool same_coverage(std::uint32_t a, std::uint32_t b)
	{
		for (unsigned shift : {0u, 8u, 16u, 24u})
		{
			auto diff = int(a >> shift & 255) - int(b >> shift & 255);
			if (diff < -1 || diff > 1) return false;
		}
		return true;
	}

	void replay(benchmark::State& state, paint::Extent size, Result<paint::Scene> scene, bool cold,
		std::vector<paint::Scene> const& warm = {}, bool antialiased_samples = false)
	{
		Executor pool(2);
		paint::Output output(size);
		auto slot = paint::Buffer::allocate(size);
		if (!slot || !scene) return state.SkipWithError("raster fixture");
		auto frame = [&](paint::Scene const& input)
		{
			return present(pool, output, *slot, size, input);
		};
		if (!frame(*scene)) return state.SkipWithError("raster reference");
		std::vector reference(slot->pixels().begin(), slot->pixels().end());
		for (auto& previous : warm)
			if (!frame(previous)) return state.SkipWithError("history warm-up");
		// A8 coverage and direct rasterization can round the last bit
		// differently. Check every channel during promotion, then require
		// the settled image to stay bit-exact across replays.
		auto equivalent = [antialiased_samples](std::uint32_t a, std::uint32_t b)
		{
			return a == b || (antialiased_samples && same_coverage(a, b));
		};
		for (int i = 0; i < 3; ++i)
			if (!frame(*scene) || !std::ranges::equal(reference, slot->pixels(), equivalent))
				return state.SkipWithError("retained pixels differ from fresh replay");
		std::ranges::copy(slot->pixels(), reference.begin());
		if (!frame(*scene) || !std::ranges::equal(reference, slot->pixels()))
			return state.SkipWithError("unstable retained pixels");
		for (auto _ : state)
		{
			if (cold) output.clear_layers();
			if (!frame(*scene)) return state.SkipWithError("raster replay");
		}
		state.counters["retained_bytes"] = double(output.layer_bytes());
	}

	// Vary only accepted history. The measured repair, sample and output are identical.
	void phases(benchmark::State& state)
	{
		paint::Recorder rec;
		rec.draw({{0, 0, 6, 6}, {0xffa0c0ff}, 2});
		auto child = std::move(rec).finish();
		if (!child) return state.SkipWithError("phase source");
		auto at = [&](double x)
		{
			paint::Recorder page;
			page.place(*child, {x, 0}, {}, 0.5);
			return std::move(page).finish();
		};
		std::vector<paint::Scene> warm;
		for (int i = 1; i < state.range(0); ++i)
		{
			auto placed = at(double(i) / state.range(0));
			if (!placed) return state.SkipWithError("phase placement");
			warm.push_back(std::move(*placed));
		}
		replay(state, {128, 128}, at(0), false, warm);
	}
	BENCHMARK(phases)->Arg(1)->Arg(32)->Arg(256)->UseRealTime()->MeasureProcessCPUTime();

	// Compare identical repair demand on a stable scene. "Cold" resets only
	// the history before each frame, not the backing or the Blend2D pipelines.
	void layer(benchmark::State& state, Ink ink, bool cold)
	{
		replay(state, {128, 128}, tile(ink), cold, {}, ink == Ink::rings);
	}

	void insets(benchmark::State& state, bool shaded)
	{
		paint::Recorder recorder;
		for (unsigned i = 0; i < 12; ++i)
		{
			paint::Rect box{.25 + 320 * (i % 3), .5 + 160 * (i / 3), 310, 150};
			recorder.draw({box, {0xff283e3a}, 12});
			if (shaded) recorder.inner_shadow({box, {0xa8006a03}, 7, 3, 12});
		}
		replay(state, {960, 640}, std::move(recorder).finish(), false);
	}

	// Load and parse once in both arms. Repair the same toolbar or grid in
	// full, varying only whether prior samples survive between submissions.
	void artwork(benchmark::State& state, bool cold)
	{
		std::vector<paint::Asset> sources;
		for (auto name : {"boxes", "check", "eye", "eye-off", "pencil", "plus", "search", "trash"})
		{
			auto path = std::string("assets/wfgui/market/wfgui-") + name + ".svg";
			auto asset = paint::Asset::open(path.c_str());
			if (!asset) return state.SkipWithError("missing packaged vector");
			sources.emplace_back(std::move(*asset));
		}
		paint::Recorder recorder;
		int rows = int(state.range(0));
		for (int y = 0; y < rows; ++y)
			for (std::size_t x = 0; x < sources.size(); ++x)
				recorder.draw(paint::Picture{sources[x], {4.25 + 32 * x, 4.5 + 32 * y, 24, 24}});
		replay(state, {256, 32 * rows}, std::move(recorder).finish(), cold, {}, true);
	}

	BENCHMARK_CAPTURE(artwork, cold, true)->ArgName("rows")->Arg(1)->Arg(16)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(artwork, warm, false)->ArgName("rows")->Arg(1)->Arg(16)->UseRealTime()->MeasureProcessCPUTime();

	enum class Variation
	{
		geometry,
		tint,
		none
	};

	void stamps(benchmark::State& state, Variation variation, bool cold)
	{
		paint::Recorder recorder;
		for (unsigned i = 0; i < 256; ++i)
		{
			auto x = 32. * (i % 16) + 2.25;
			auto y = 32. * (i / 16) + 2.;
			auto color = paint::Color{0xff204060u + (variation == Variation::tint ? i : 0)};
			auto radius = variation == Variation::geometry ? 13. + i / 256. : 14.;
			recorder.draw({{x, y, 28, 28}, color, radius, 1.5});
		}
		replay(state, {512, 512}, std::move(recorder).finish(), cold, {}, true);
	}

	BENCHMARK_CAPTURE(stamps, distinct, Variation::geometry, false)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(stamps, colors, Variation::tint, false)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(stamps, repeated, Variation::none, false)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(stamps, repeated_cold, Variation::none, true)->UseRealTime()->MeasureProcessCPUTime();

	// Keep the two arms pixel-identical. Move every pair to a new device
	// phase each tick; optionally withdraw its second consumer on odd ticks.
	void stamp_demand(benchmark::State& state, bool tagged)
	{
		constexpr paint::Extent size{512, 512};
		Executor pool(2);
		paint::Output output(size);
		auto slot = paint::Buffer::allocate(size);
		auto reference = paint::Buffer::allocate(size);
		if (!slot || !reference) return state.SkipWithError("stamp demand buffers");
		std::vector<paint::Scene> scenes;
		for (unsigned tick = 0; tick < 32; ++tick)
		{
			paint::Recorder page;
			for (unsigned i = 0; i < 128; ++i)
			{
				auto phase = (i * 32 + tick) / 4096.;
				auto x = 64. * (i % 8) + 2. + phase;
				auto y = 32. * (i / 8) + 2.;
				for (unsigned j = 0; j < 2; ++j)
				{
					if (j && state.range(0) && tick % 2) continue;
					auto site = tagged ? paint::DrawSite::mounted(i + 1, j) : paint::DrawSite{};
					page.draw({{x + j * 32, y, 28, 28}, {0xff204060}, 14, 1.5, site});
				}
			}
			auto scene = std::move(page).finish();
			if (!scene) return state.SkipWithError("stamp demand scene");
			paint::Output fresh(size);
			if (!present(pool, fresh, *reference, size, *scene) || !present(pool, output, *slot, size, *scene) ||
				!std::ranges::equal(reference->pixels(), slot->pixels(), same_coverage))
				return state.SkipWithError("stamp prediction changed the sampled ink");
			scenes.push_back(std::move(*scene));
		}
		std::size_t tick{};
		for (auto _ : state)
			if (!present(pool, output, *slot, size, scenes[tick++ % scenes.size()]))
				return state.SkipWithError("stamp demand replay");
	}

	BENCHMARK_CAPTURE(stamp_demand, untagged, false)
		->ArgName("withdraw")
		->Arg(0)
		->Arg(1)
		->UseRealTime()
		->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(stamp_demand, tagged, true)
		->ArgName("withdraw")
		->Arg(0)
		->Arg(1)
		->UseRealTime()
		->MeasureProcessCPUTime();

	BENCHMARK_CAPTURE(insets, background, false)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(insets, shadow, true)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(layer, fills_cold, Ink::solid, true)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(layer, fills_warm, Ink::solid, false)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(layer, rings_cold, Ink::rings, true)->UseRealTime()->MeasureProcessCPUTime();
	BENCHMARK_CAPTURE(layer, rings_warm, Ink::rings, false)->UseRealTime()->MeasureProcessCPUTime();
} // namespace
