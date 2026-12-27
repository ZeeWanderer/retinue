module;

#include <algorithm>
#include <args.hxx>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.inspect.memory.commands;
import retinue.inspect.arguments;
import retinue.inspect.memory.query;
import retinue.inspect.memory.watch;

namespace retinue::inspect
{
	namespace
	{
		using memory::Range;
		using session::Address;

		std::string pattern(std::string const& input)
		{
			std::string bytes;
			for (auto c : input)
				if (c != ' ' && c != ':' && c != '-' && c != '_') bytes += c;
			std::string_view s(bytes);
			if (s.starts_with("0x") || s.starts_with("0X")) s.remove_prefix(2);
			if (s.size() % 2 || s.size() > 8192) return {};
			std::string result;
			while (!s.empty())
			{
				unsigned value;
				auto [at, ec] = std::from_chars(s.data(), s.data() + 2, value, 16);
				if (ec != std::errc{} || at != s.data() + 2) return {};
				result.push_back(static_cast<char>(value));
				s.remove_prefix(2);
			}
			return result;
		}
	} // namespace

	export struct MemoryCommands
	{
		bool game_scope;
		Branch group;
		args::Command maps{group, "maps", "Show mappings and available ranges."};
		args::Command read{group, "read", "Write a selected range as raw bytes."};
		args::Command find{group, "find", "Find UTF-8 text."};
		args::Command scan{group, "scan", "Find hexadecimal bytes."};
		args::Command refs{group, "refs", "Find references to a selected address range."};
		args::Command path{group, "path", "Trace an address path within selected ranges."};
		args::Command capture{group, "capture", "Retain selected ranges in a new directory."};
		args::Command watch{group, "watch", "Record changes to selected ranges."};
		args::Command replay{group, "replay", "Summarize a recording or retrieve a retained sample."};

		Option pid{
			maps, "pid", game_scope ? "Select one Warframe process" : "Select a process", {"pid"}, Options::Single};
		Option input{maps, "directory", game_scope ? "Read memory or UI evidence" : "Read memory evidence", {"capture"},
			Options::Single};
		String start{read, "address", "First address", Options::Required};
		String bytes{read, "length", "Bytes to return", Options::Required};
		String needle{find, "text", "Text to find", Options::Required};
		String hex{scan, "bytes", "Hexadecimal pattern", Options::Required};
		String root{path, "root", "Start address", Options::Required};
		String target{refs, "target", "Target address", Options::Required};
		Option length{refs, "length", "Target length", {"length"}, "1", Options::Single};
		SelectionArgs selection{find};
		Option limit{find, "count", "Maximum matches", {"limit"}, "4096", Options::Single};
		Option budget{find, "bytes", "Maximum bytes to inspect", {"max-bytes"}, "1073741824", Options::Single};
		Option size{path, "bytes", "Bytes per block", {"block-size"}, "512", Options::Single};
		Option depth{path, "depth", "Maximum traversal depth", {"depth"}, "16", Options::Single};
		Option blocks{path, "blocks", "Maximum blocks", {"blocks"}, "8192", Options::Single};
		Option stride{path, "stride", "Field stride in bytes", {"stride"}, "8", Options::Single};
		args::ValueFlagList<std::string> roots{capture, "address", "Root address, repeatable", {"root"}};
		String directory{capture, "directory", "New private output directory", Options::Required};
		RecordingArgs recording{watch};
		String file{replay, "file", "Recording file", Options::Required};
		Option sample{replay, "index", "Sample index", {"sample"}, Options::Single};

		explicit MemoryCommands(args::Command& parent, bool game)
			: game_scope(game),
			  group(parent, "memory", game ? "Inspect Warframe observations." : "Inspect an explicit PID or recording.")
		{
			for (auto command : {&find, &scan, &refs, &path, &read, &capture, &watch})
			{
				command->Add(pid);
				command->Add(input);
			}
			for (auto command : {&scan, &refs, &path, &capture}) selection.attach(*command);
			watch.Add(selection.ranges);
			for (auto command : {&scan, &refs})
			{
				command->Add(limit);
				command->Add(budget);
			}
			path.Add(target);
			path.Add(length);
			capture.Add(size);
			capture.Add(depth);
			capture.Add(blocks);
			capture.Add(stride);
		}

		int execute()
		{
			using namespace std::chrono;
			if (replay)
			{
				std::uint64_t index{};
				if (sample && !number(*sample, index)) return usage("invalid sample index");
				return finish(memory::replay(*file, sample ? std::optional{index} : std::nullopt));
			}
			if (!maps && !read && !find && !scan && !refs && !path && !capture && !watch)
				return usage("expected memory command");
			int process{};
			if (pid && input) return usage("--pid and --capture are mutually exclusive");
			if (!game_scope && !pid && !input) return usage("expected --pid or --capture");
			if (pid && (!number(*pid, process) || process <= 0)) return usage("expected a positive PID");
			if (input && input->empty()) return usage("empty capture path");
			memory::Selection select;
			if (auto ok = selection.parse(select); !ok) return usage(ok.error().operation);
			session::Limits limits{minutes(5), 32u << 20, capture ? 65536u : 0u};
			journal::Options timing{};
			if (watch)
			{
				if (!memory::watchable(select.ranges))
					return usage("expected 1..64 disjoint ranges totaling up to 64 KiB");
				if (!recording.parse(timing)) return usage("invalid recording path, duration, interval or size limit");
				limits.duration = ceil<milliseconds>(timing.duration) + std::chrono::seconds(5);
				limits.bytes = (timing.duration / timing.interval + 1) * 65536ull;
			}
			Range r{};
			if (read && (!interval(*start, *bytes, r) || r.size() > (1u << 20)))
				return usage("expected 1..1048576 bytes");
			if ((refs || path) && !interval(*target, *length, r)) return usage("invalid target range");
			memory::Walk options;
			if ((path || capture) &&
				(!number(*size, options.block_size) || !number(*depth, options.depth) ||
					!number(*blocks, options.blocks) || !number(*stride, options.stride) || !options.valid()))
				return usage("invalid traversal bounds or over 32 MiB");
			std::vector<Address> addresses;
			Address first{};
			if (path && !address(*root, first)) return usage("invalid root address");
			for (auto const& s : roots.Get())
				if (!address(s, addresses.emplace_back())) return usage("invalid root address");
			if (capture &&
				(addresses.size() > 64 || (addresses.empty() && select.ranges.empty()) || directory->empty()))
				return usage("expected a new directory and --root or --range; up to 64 roots");
			unsigned count{};
			auto query = scan ? pattern(*hex) : *needle;
			if ((find || scan) && (query.empty() || query.size() > 4096)) return usage("invalid or oversized pattern");
			if ((find || scan || refs) && (!number(*limit, count) || !count || count > 1000000 ||
											  !number(*budget, limits.bytes) || !limits.bytes))
				return usage("invalid scan budget");
			auto source = memory::open(pid ? std::optional{process} : std::nullopt, *input, limits, game_scope);
			if (!source) return finish(std::unexpected(source.error()));
			if (maps) return finish(memory::maps(*source));
			if (read) return finish(memory::read(*source, r));
			if (watch) return finish(memory::watch(*source, select.ranges, *recording.output, timing));
			if (path) return finish(memory::path(*source, select, options, first, r));
			if (capture) return finish(memory::retain(*source, select, options, addresses, *directory));
			return finish(
				memory::search(*source, select, query, refs ? std::optional{r} : std::nullopt, count, limits.bytes));
		}
	};
} // namespace retinue::inspect
