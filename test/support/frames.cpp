module;
#include <algorithm>
#include <args.hxx>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <expected>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.test.frames;
import retinue.arguments;

namespace retinue::bench
{
	using namespace std::chrono_literals;
	using Clock = ui::Time::clock;

	// ru_maxrss may include the pre-exec launcher. Inspect this address space
	// while the mounted tree, cache and all presentation buffers are still live.
	bool memory(Run& run)
	{
		auto file = std::fopen("/proc/self/status", "r");
		if (!file) return false;
		char line[256];
		while (std::fgets(line, sizeof(line), file))
		{
			if (std::sscanf(line, "VmHWM: %lu kB", &run.peak) == 1) continue;
			if (std::sscanf(line, "VmRSS: %lu kB", &run.resident) == 1) break;
		}
		std::fclose(file);
		return run.peak && run.resident;
	}

	double ms(ui::Time a, ui::Time b)
	{
		return std::chrono::duration<double, std::milli>(b - a).count();
	}

	std::size_t area(paint::Damage const& damage)
	{
		std::size_t pixels{};
		for (auto box : damage.boxes()) pixels += std::size_t(box.x2 - box.x1) * (box.y2 - box.y1);
		return pixels;
	}

	Result<ui::ScrollArea> lower_list(ui::Interaction const& input)
	{
		auto& layout = *input.accepted();
		auto bounds = layout.hit_bounds();
		for (double y = bounds.bottom() - 8; y >= bounds.y; y -= 12)
			for (double x = bounds.x + 8; x < bounds.x + bounds.width; x += 16)
				if (auto area = layout.scroll_at({x, y}); area && area->maximum > 0) return *area;
		return fail(Errc::invalid, "missing scrolling list");
	}

	Result<Run> measure(Options const& options, compute::Executor& executor, session::Controller& app,
		ui::ViewTree& tree, ui::Fonts fonts, Trace& trace, double scale, unsigned rate)
	{
		auto [name, size, percent, count, buffers] = options;
		auto owner = session::Pump::open(executor, size, scale);
		if (!owner) return std::unexpected(owner.error());
		auto& pump = **owner;
		session::Controls controls(app);
		controls.attach(&tree);
		session::Poll poll;
		auto repaint = name.ends_with("-repaint");
		bool reflow = name == "foundry-reflow";
		// A remapped backing has unknown contents but the same physical pages.
		// This forces repair without timing allocation or losing warm scene state.
		auto words = std::size_t(size.width) * size.height;
		std::vector<std::shared_ptr<std::uint32_t[]>> storage;
		std::vector<paint::Buffer> slots;
		for (unsigned i = 0; i < buffers; ++i)
		{
			if (repaint || reflow) storage.emplace_back(new (std::nothrow) std::uint32_t[words]);
			auto slot = repaint || reflow ? paint::Buffer::map(size, size.width, storage.back(), words) :
			                                paint::Buffer::allocate(size);
			if (!slot) return std::unexpected(slot.error());
			slots.push_back(std::move(*slot));
		}
		Run run;
		run.ticks = trace.ticks;
		run.workers = executor.size();
		run.frames.reserve(count);
		auto start = Clock::now();
		constexpr unsigned warmup = 24;
		std::clock_t cpu{};
		std::uint32_t corner{};
		ui::ir::Snapshot displayed;
		std::vector<paint::Damage> history(buffers);
		unsigned presented{};
		for (unsigned n = 0; n <= count + warmup; ++n)
		{
			auto now = start + std::chrono::nanoseconds(1s) * n / rate;
			auto index = presented % buffers;
			auto& slot = slots[index];
			// Change the physical target and the proposal together. Keep each slot's
			// pages warm to separate reflow from compositor and mapping costs.
			if (reflow && n)
			{
				size.width = options.size.width - int(n % 12) * 8;
				auto mapped = paint::Buffer::map(size, size.width, storage[index], words);
				if (!mapped) return std::unexpected(mapped.error());
				slot = std::move(*mapped);
			}
			if (repaint && n >= buffers)
			{
				auto mapped = paint::Buffer::map(size, size.width, storage[index], words);
				if (!mapped) return std::unexpected(mapped.error());
				slot = std::move(*mapped);
				// Prove a backing with no history is restored even though the
				// semantic damage of an unchanged frame may be empty.
				storage[index][words - 1] = corner ? 0 : 0xffffffff;
			}
			if (n == warmup + 1) cpu = std::clock();
			auto begin = Clock::now();
			if (n)
			{
				if (reflow)
				{
					if (auto ok = pump.resize(size, scale); !ok) return std::unexpected(ok.error());
					trace.resize(size);
				}
				if (auto ok = trace.input(n, now, controls, pump.input()); !ok) return std::unexpected(ok.error());
			}
			auto input = Clock::now();
			trace.publish();
			controls.tick(now);
			if (!trace.ticks || !n || tree.pending() || tree.animating() ||
				tree.deadline().value_or(ui::Time::max()) <= now)
			{
				auto next = tree.update(now);
				if (!next) return std::unexpected(next.error());
				if (repaint || reflow || *next != displayed)
				{
					displayed = std::move(*next);
					pump.request({displayed, {size.width / scale, size.height / scale}, fonts});
				}
				else if (!pump.wanted()) controls.presented(pump.input(), now);
			}
			auto update = Clock::now();
			auto submit = update, ready = update, end = update;
			bool render = pump.wanted();
			if (!render && (!trace.ticks || !n)) return fail(Errc::invalid, "input did not produce a frame", n);
			if (render)
			{
				if (auto ok = pump.start(std::move(slot), now); !ok) return std::unexpected(ok.error());
				submit = Clock::now();
				poll.clear();
				auto signal = poll.add(pump.fd());
				if (auto ok = poll.wait(submit + 5s); !ok) return std::unexpected(ok.error());
				ready = Clock::now();
				if (!poll.readable(signal)) return fail(Errc::io, "frame timeout");
				auto frame = pump.finish(
					[&](auto&, auto const& damage, auto&) noexcept
					{
						history[index] = damage;
						return true;
					});
				if (!frame) return std::unexpected(frame.error());
				if (!*frame || !(**frame).attached) return fail(Errc::invalid, "frame was not attached");
				slot = std::move((**frame).buffer);
				controls.presented(pump.input(), now);
				end = Clock::now();
				if (!n) run.first = ms(begin, end);
				if (auto ok = history[index].status(); !ok) return std::unexpected(ok.error());
				++presented;
			}
			if (name == "idle" && n > warmup && render) return fail(Errc::invalid, "idle produced a frame", n);
			if (n == warmup + count)
			{
				auto stop = std::clock();
				if (cpu < 0 || stop < cpu) return fail(Errc::io, "read process CPU time");
				run.cpu_ms_per_sample = 1000. * (stop - cpu) / CLOCKS_PER_SEC / count;
			}
			if (repaint)
			{
				if (!n) corner = slot.pixels().back();
				else if (slot.pixels().back() != corner) return fail(Errc::invalid, "backing was not restored", n);
			}
			if (auto ok = trace.accepted(n, pump.input(), run); !ok) return std::unexpected(ok.error());
			if (n > warmup)
			{
				// Pump exposes changes, not Pass::repairs(). For this round-robin pool,
				// Output::prepare + Pass::render repair the union since this slot's last use.
				std::size_t pixels{}, repairs{};
				if (render)
				{
					pixels = area(history[index]);
					if (reflow)
					{
						repairs = std::size_t(size.width) * size.height;
						if (pixels != repairs) return fail(Errc::invalid, "incomplete resize damage", n);
					}
					else if (repaint || presented <= buffers) repairs = words;
					else
					{
						paint::Damage region;
						for (auto const& changes : history) region.merge(changes);
						if (auto ok = region.status(); !ok) return std::unexpected(ok.error());
						repairs = area(region);
					}
				}
				run.frames.push_back({ms(begin, end), ms(begin, input), ms(input, update), ms(update, submit),
					ms(submit, ready), ms(ready, end), trace.first, pixels, repairs, pump.layer_bytes(), render});
			}
		}
		if (auto ok = trace.finish(
				start + std::chrono::nanoseconds(1s) * (count + warmup + 1) / rate, controls, pump.input());
			!ok)
			return std::unexpected(ok.error());
		if (!memory(run)) return fail(Errc::io, "read process memory");
		return run;
	}

	// The existing GUI report reader consumes a list of cases. Serialize only after
	// all samples, so allocation and filesystem work cannot distort frame times.
	bool report(Options const& options, Run const& run)
	{
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> doc(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		auto [name, size, scale, count, buffers] = options;
		auto d = doc.get();
		auto rows = yyjson_mut_arr(d);
		auto row = yyjson_mut_arr_add_obj(d, rows);
		yyjson_mut_doc_set_root(d, rows);
		if (!row || !yyjson_mut_obj_add_str(d, row, "case", name.data()) ||
			!yyjson_mut_obj_add_uint(d, row, "width", size.width) ||
			!yyjson_mut_obj_add_uint(d, row, "height", size.height) ||
			!yyjson_mut_obj_add_uint(d, row, "scale", scale) || !yyjson_mut_obj_add_uint(d, row, "mode", buffers) ||
			!yyjson_mut_obj_add_bool(d, row, "live", false) ||
			!yyjson_mut_obj_add_uint(d, row, "actual_threads", run.workers) ||
			!yyjson_mut_obj_add_uint(d, row, "items", run.items) ||
			!yyjson_mut_obj_add_uint(d, row, "columns", run.columns) ||
			!yyjson_mut_obj_add_uint(d, row, "visible_cards", run.visible) ||
			!yyjson_mut_obj_add_uint(d, row, "peak_rss_kib", run.peak) ||
			!yyjson_mut_obj_add_uint(d, row, "rss_kib", run.resident) ||
			!yyjson_mut_obj_add_str(d, row, "repair_source", "accepted-damage-union") ||
			!yyjson_mut_obj_add_real(d, row, "process_cpu_ms_per_tick", run.cpu_ms_per_sample) ||
			!yyjson_mut_obj_add_real(d, row, "first_frame_ms", run.first))
			return false;
		if (!run.ticks && !yyjson_mut_obj_add_real(d, row, "process_cpu_ms_per_frame", run.cpu_ms_per_sample))
			return false;
		auto samples = yyjson_mut_obj_add_arr(d, row, "samples");
		for (auto& f : run.frames)
		{
			auto v = yyjson_mut_arr_add_obj(d, samples);
			if (!v || !yyjson_mut_obj_add_real(d, v, "total_ms", f.total) ||
				!yyjson_mut_obj_add_real(d, v, "input_ms", f.input) ||
				!yyjson_mut_obj_add_real(d, v, "update_ms", f.update) ||
				!yyjson_mut_obj_add_real(d, v, "submit_ms", f.submit) ||
				!yyjson_mut_obj_add_real(d, v, "wait_ms", f.wait) ||
				!yyjson_mut_obj_add_real(d, v, "finish_ms", f.finish) ||
				!yyjson_mut_obj_add_uint(d, v, "first", f.first) ||
				!yyjson_mut_obj_add_bool(d, v, "presented", f.presented) ||
				!yyjson_mut_obj_add_uint(d, v, "damage_pixels", f.pixels) ||
				!yyjson_mut_obj_add_uint(d, v, "repair_pixels", f.repairs) ||
				!yyjson_mut_obj_add_uint(d, v, "layer_bytes", f.layers))
				return false;
		}
		return yyjson_mut_write_fp(stdout, d, 0, nullptr, nullptr);
	}
	int run(int argc, char** argv, char const* binary, std::span<char const* const> cases, paint::Extent size,
		Result<Run> (*replay)(Options const&))
	{
		std::string names;
		for (auto name : cases)
		{
			if (!names.empty()) names += ", ";
			names += name;
		}
		arguments::Parser cli(binary, "Measure input through accepted frame. Writes JSON to stdout.");
		arguments::Option name(cli, "workload", names, {"case"});
		arguments::Option width(cli, "pixels", "Backing width", {"width"});
		arguments::Option height(cli, "pixels", "Backing height", {"height"});
		arguments::Option scale(cli, "percent", "UI scale, 90 to 200", {"scale"});
		arguments::Option count(cli, "count", "Ticks after warmup, 1 to 10000", {"samples"});
		arguments::Option buffers(cli, "count", "Rotate between 1 to 3 released buffers", {"buffers"});
		if (auto code = cli.parse(argc, argv)) return *code;
		auto number = [](arguments::Option& opt, unsigned fallback)
		{
			if (!opt) return fallback;
			unsigned n{};
			auto& value = args::get(opt);
			auto end = value.data() + value.size();
			auto parsed = std::from_chars(value.data(), end, n);
			return parsed.ec == std::errc{} && parsed.ptr == end ? n : 0u;
		};
		auto s = number(scale, 100), n = number(count, 180), b = number(buffers, 2);
		auto w = number(width, size.width), h = number(height, size.height);
		auto found = std::ranges::find(cases, std::string_view(name ? args::get(name) : cases.front()));
		if (found == cases.end() || s < 90 || s > 200 || !n || n > 10000 || !b || b > 3 || w < 800 || w > 3840 ||
			h < 480 || h > 2160)
		{
			std::fputs("Invalid workload or option. See --help.\n", stderr);
			return 2;
		}
		Options options{*found, {int(w), int(h)}, s, n, b};
		auto result = replay(options);
		if (!result)
		{
			auto why = result.error().operation;
			std::fprintf(stderr, "%s: %.*s (%u)\n", binary, int(why.size()), why.data(), result.error().detail);
			return 1;
		}
		return report(options, *result) ? 0 : 1;
	}
} // namespace retinue::bench
