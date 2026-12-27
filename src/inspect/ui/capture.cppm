module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.ui.capture;
export import retinue.inspect.ui.text;
import retinue.warframe.recording;
import retinue.inspect.files;

namespace retinue::inspect::screens
{
	namespace
	{
		using namespace warframe::ui;
		using namespace std::chrono;
		using memory::Source;

		using namespace warframe::recording;

		// Seed every movie before following links. A shared block belongs to the
		// first shortest path; do not rediscover it independently for each root.
		Status graph(Observation& memory, Evidence& evidence, std::span<Address const> text)
		{
			struct Work
			{
				Address address;
				unsigned depth, root;
			};
			std::vector<Work> queue;
			std::vector<unsigned> counts;
			auto block = [](Address p)
			{
				return p & ~Address(block_size - 1);
			};
			auto seed = [&](Address at, std::size_t length)
			{
				if (length > UINT64_MAX - at) return;
				for (auto a = block(at); a < at + length && a <= UINT64_MAX - block_size; a += block_size)
				{
					if (queue.size() == max_blocks)
					{
						evidence.partial = true;
						return;
					}
					if (evidence.depths.emplace(a, 0).second)
					{
						queue.push_back({a, 0, static_cast<unsigned>(counts.size())});
						counts.push_back(1);
					}
				}
			};
			for (auto& m : evidence.data.movies)
			{
				seed(m.record, 104);
				seed(m.label, m.path.size() + 1);
				if (m.record >= 0xc0) seed(m.record - 0xc0, 0xc0);
			}
			for (auto p : text) seed(p, block_size);

			memory.start_recording(max_blocks);
			for (std::size_t i = 0; i < queue.size(); ++i)
			{
				auto [at, depth, root] = queue[i];
				auto r = memory.mapping(at, 1);
				auto length = memory.available(at, block_size);
				if (!r || !r->heap() || !length)
				{
					evidence.partial = true;
					continue;
				}
				std::array<char, block_size> bytes;
				auto ok = memory.read(at, std::span(bytes).first(length));
				if (!ok)
				{
					if (ok.error().code == Errc::cancelled) return ok;
					evidence.partial = true;
					continue;
				}
				unsigned children = 0;
				for (std::size_t off = 0; off + 8 <= length; off += 8)
				{
					Address pointer;
					std::memcpy(&pointer, bytes.data() + off, 8);
					if (!pointer || pointer % 8) continue;
					auto target = block(pointer);
					if (evidence.depths.contains(target)) continue;
					auto region = memory.mapping(pointer, 1);
					if (!region || !region->heap()) continue;
					if (queue.size() == max_blocks || depth >= depth_limit || counts[root] >= per_root ||
						children >= fanout)
					{
						evidence.partial = true;
						break;
					}
					++children;
					++counts[root];
					evidence.depths.emplace(target, depth + 1);
					queue.push_back({target, depth + 1, root});
				}
			}
			return {};
		}

		Result<Evidence> collect(
			Source& source, Result<Reader> const& r, Output root, std::span<std::string const> terms)
		{
			Evidence result;
			auto scan = root.object("scan");
			std::string_view reason = "explicit text search";
			if (terms.empty() && r && typed(source))
			{
				auto data = warframe::recording::observe(source.memory, *r, scan);
				if (data) return data;
				reason = data.error().operation;
				source.memory.start_recording(0);
			}
			else if (!r) reason = r.error().operation;
			else if (terms.empty()) reason = "discovery recording";
			std::vector<Address> matches;
			if (!terms.empty())
			{
				auto found = search_text(source, terms, root.object("text"));
				if (!found) return std::unexpected(found.error());
				matches = std::move(*found);
			}
			auto broad = discover(source);
			if (!broad) return std::unexpected(broad.error());
			scan.text("method", "heap_graph");
			scan.text("reason", reason);
			scan.discovery(*broad);
			result.data = std::move(broad->registry);
			if (auto ok = graph(source.memory, result, matches); !ok) return std::unexpected(ok.error());
			return result;
		}

	} // namespace

	export Status retain(memory::Source& source, std::string const& output, std::span<std::string const> terms)
	{
		auto now =
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
				.count();
		Record report;
		Output root{report, report.root};
		root.number("schema", 5);
		root.number("captured_at_unix_ms", source.game ? now : source.timestamp);
		source.describe_identity(report, report.root);
		auto r = reader(source);
		if (r) warframe::recording::display(report.doc, root.object("scaleform").node, r->layout);
		else root.text("scaleform_error", r.error().operation);
		auto data = collect(source, r, root, terms);
		if (!data) return std::unexpected(data.error());
		auto& memory = source.memory;
		auto& captured = memory.recorded();
		if (auto ok = warframe::recording::finish(root, source.pid, memory, *data); !ok) return ok;
		auto elapsed = memory.elapsed().count();
		bool truncated = data->partial || captured.truncated || memory.capture().truncated;
		files::JsonText json(yyjson_mut_val_write(report.root, 0, nullptr), std::free);
		if (!json) return fail(Errc::decode, "serialize UI recording");
		auto ok = capture::bundle(output, memory, "scaleform-memory.bin", "ui.json", json.get());
		if (!ok) return ok;
		Record summary;
		auto info = Output{summary, summary.root}.object("evidence");
		std::filesystem::path dir(output);
		info.text("report", (dir / "ui.json").native());
		info.text("maps", (dir / "maps.txt").native());
		info.text("memory", (dir / "scaleform-memory.bin").native());
		info.number("blocks", captured.blocks.size());
		info.number("bytes", captured.data.size());
		info.number("movies", data->data.movies.size());
		info.number("duration_ms", elapsed);
		info.flag("truncated", truncated);
		return summary.print();
	}
} // namespace retinue::inspect::screens
