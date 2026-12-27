module;

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.memory.watch;
export import retinue.inspect.memory.journal;
import retinue.inspect.files;
import retinue.inspect.memory.ranges;

namespace retinue::inspect::memory
{
	namespace
	{
		constexpr auto schema = "wfinspect.memory-watch";
		struct Sample
		{
			std::string bytes;
			std::string_view error;
			bool operator==(Sample const&) const = default;
		};
	} // namespace

	export bool watchable(std::vector<Range> ranges)
	{
		if (ranges.empty() || ranges.size() > 64) return false;
		std::ranges::sort(ranges, {}, &Range::start);
		Address last = 0, remaining = 65536;
		for (auto r : ranges)
		{
			if (r.start < last || r.size() > remaining || !r.size()) return false;
			remaining -= r.size();
			last = r.end;
		}
		return true;
	}

	export Status watch(
		Source& source, std::vector<Range> const& ranges, std::string const& output, journal::Options options)
	{
		auto header = [&](Record& r, yyjson_mut_val* node)
		{
			source.describe(r, yyjson_mut_obj_add_obj(r.doc, node, "memory"));
			auto list = yyjson_mut_obj_add_arr(r.doc, node, "ranges");
			for (auto range : ranges)
			{
				auto n = yyjson_mut_arr_add_obj(r.doc, list);
				yyjson_mut_obj_add_uint(r.doc, n, "start", range.start);
				yyjson_mut_obj_add_uint(r.doc, n, "end", range.end);
			}
			yyjson_mut_obj_add_str(
				r.doc, node, "semantics", "sampled bytes; changes between polls can be missed; ranges are not atomic");
		};
		std::vector<Sample> previous, current(ranges.size());
		auto sample = [&](journal::Writer& writer, std::uint64_t index) -> Status
		{
			if (!source.memory.current()) return fail(Errc::invalid, "game session ended during recording");
			for (std::size_t i = 0; i < ranges.size(); ++i)
			{
				auto& item = current[i];
				item.bytes.resize(ranges[i].size());
				auto ok = source.memory.read(ranges[i].start, item.bytes);
				if (!ok)
				{
					if (ok.error().code == Errc::cancelled) return ok;
					++writer.summary.unavailable;
					item.error = ok.error().operation;
					item.bytes.clear();
				}
				else item.error = {};
			}
			if (current == previous) return {};
			Record r;
			r.number("index", index);
			auto blocks = yyjson_mut_obj_add_arr(r.doc, r.root, "blocks");
			for (std::size_t i = 0; i < ranges.size(); ++i)
			{
				auto node = yyjson_mut_arr_add_obj(r.doc, blocks);
				yyjson_mut_obj_add_uint(r.doc, node, "address", ranges[i].start);
				yyjson_mut_obj_add_uint(r.doc, node, "length", ranges[i].size());
				auto& block = current[i];
				if (block.error.empty()) yyjson_mut_obj_add_strcpy(r.doc, node, "hex", hex(block.bytes).c_str());
				else yyjson_mut_obj_add_strn(r.doc, node, "error", block.error.data(), block.error.size());
			}
			previous = current;
			return writer.append("sample", r);
		};
		return journal::record(output, schema, options, header, sample,
			[](Fields out, journal::Summary const& stats) { stats.write(out); });
	}

	export Status replay(std::string const& file, std::optional<std::uint64_t> requested)
	{
		files::Json selected(nullptr, yyjson_doc_free);
		Record out;
		std::optional<std::uint64_t> previous, retained;
		std::uint64_t count = 0;
		bool started = false;
		auto complete = journal::replay(file,
			[&](std::string_view kind, yyjson_val* payload, files::Json row) -> Status
			{
				if (!started)
				{
					if (kind != "start" || files::string(yyjson_obj_get(payload, "schema")) != schema ||
						capture::number(payload, "version") != 1)
						return fail(Errc::decode, "invalid memory recording header");
					started = true;
					out.put("header", yyjson_val_mut_copy(out.doc, payload));
				}
				else if (kind == "sample")
				{
					auto index = capture::number(payload, "index");
					if (!index || (previous && *index <= *previous) ||
						!yyjson_is_arr(yyjson_obj_get(payload, "blocks")))
						return fail(Errc::decode, "invalid or unordered sample");
					previous = index;
					++count;
					if (requested && *index <= *requested) selected = std::move(row);
				}
				else if (kind == "summary")
				{
					retained = capture::number(payload, "retained_through_sample");
					if (previous && (!retained || *retained < *previous))
						return fail(Errc::decode, "summary contradicts retained samples");
					out.put("summary", yyjson_val_mut_copy(out.doc, payload));
				}
				else if (kind != "sampling_gap") return fail(Errc::decode, "unexpected recording event");
				return {};
			});
		if (!complete) return std::unexpected(complete.error());
		if (!started) return fail(Errc::decode, "recording has no header");
		auto last = *complete ? retained : previous;
		if (requested && (!selected || !last || *last < *requested))
			return fail(Errc::invalid, "sample is beyond retained recording coverage");
		if (!*complete) yyjson_mut_obj_add_null(out.doc, out.root, "summary");
		out.field("path", file.c_str());
		yyjson_mut_obj_add_bool(out.doc, out.root, "complete", *complete);
		out.number("stored_samples", count);
		if (selected) out.put("sample", yyjson_val_mut_copy(out.doc, yyjson_doc_get_root(selected.get())));
		else yyjson_mut_obj_add_null(out.doc, out.root, "sample");
		return out.print();
	}
} // namespace retinue::inspect::memory
