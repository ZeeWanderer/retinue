module;

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.ui.output;
export import retinue.inspect.ui.discovery;
import retinue.warframe.recording;

namespace retinue::inspect::screens
{
	using namespace warframe::ui;
	using memory::Source;

	export struct Output : Fields
	{
		using Fields::Fields;

		void adapter(Result<Reader> const& reader) const
		{
			auto a = object("adapter");
			if (!reader)
			{
				a.text("status", "unsupported");
				a.text("reason", reader.error().operation);
				return;
			}
			a.text("status", "supported");
			a.text("id", "validated_bindings");
			yyjson_mut_arr_add_str(doc(), a.array("capabilities"), "scaleform_ui_v1");
		}
		void movie(Movie const& m) const
		{
			warframe::recording::movie(*this, m);
		}
		void snapshot(pid_t pid, Registry const& data) const
		{
			warframe::recording::snapshot(*this, pid, data);
		}
		void stats(Registry const& data) const
		{
			number("registry_entries", data.entries);
			number("flash_candidates", data.candidates);
			number("registry_bytes", data.entries * 16);
			number("total_ms", data.ms);
		}
		void discovery(Discovery const& found) const
		{
			auto n = object("metrics");
			n.number("regions", found.regions);
			n.number("mapped_bytes_per_pass", found.bytes);
			n.number("path_instances", found.paths);
			n.number("path_scan_ms", found.paths_ms);
			n.number("record_scan_ms", found.records_ms);
			n.number("total_ms", found.registry.ms);
		}
		void stats(Counts const& c) const
		{
			number("registered_objects", c.registered);
			number("containers", c.containers);
			number("child_objects", c.children);
			number("text_objects", c.text);
			number("bytes_read", c.bytes);
			number("total_ms", c.ms);
		}

		void relics(Result<Reader> const& reader, Result<Registry> const& state) const
		{
			auto select = [&]() -> Result<Selection>
			{
				if (!reader) return std::unexpected(reader.error());
				if (!state) return std::unexpected(state.error());
				return reader->selection(state->movies);
			};
			auto rewards = [&]() -> Result<Rewards>
			{
				if (!reader) return std::unexpected(reader.error());
				if (!state) return std::unexpected(state.error());
				return reader->rewards(state->movies);
			};
			probe("selection", select(),
				[](Output n, Selection const& s)
				{
					n.text("era", s.era);
					n.number("movie_record", s.record);
					n.object("scan").stats(s.scan);
				});
			probe("rewards", rewards(),
				[](Output n, Rewards const& s)
				{
					n.number("movie_record", s.record);
					auto list = n.array("names");
					for (auto& name : s.names) yyjson_mut_arr_add_strcpy(n.doc(), list, name.c_str());
					n.object("scan").stats(s.scan);
				});
		}
	};

	export Status movies(Source& source)
	{
		auto found = discover(source);
		if (!found) return std::unexpected(found.error());
		Record out;
		source.describe(out);
		Output root{out, out.root};
		root.snapshot(source.pid, found->registry);
		root.discovery(*found);
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during movie discovery");
		return out.print();
	}

	export Status objects(Source& source, std::string_view filter, unsigned text_bytes, unsigned limit)
	{
		auto r = reader(source);
		if (!r) return std::unexpected(r.error());
		auto data = observe(source, r);
		if (!data) return std::unexpected(data.error());
		Record out;
		source.describe(out);
		Output root{out, out.root};
		auto list = root.array("movies");
		for (auto& m : data->movies)
		{
			if (!m.path.contains(filter)) continue;
			auto n = root.add(list);
			n.object("movie").movie(m);
			n.probe("objects", r->objects(m, text_bytes, limit),
				[](Output value, Objects const& fields)
				{
					value.flag("truncated", fields.truncated);
					value.object("metrics").stats(fields.scan);
					auto items = value.array("objects");
					for (auto& item : fields.items)
					{
						auto text = value.add(items);
						text.number("address", item.object);
						text.number("text_address", item.address);
						text.text("name", item.name);
						if (item.value) text.text("text", *item.value);
						else yyjson_mut_obj_add_null(text.doc(), text.node, "text");
						text.flag("terminated", item.terminated);
					}
				});
		}
		if (!yyjson_mut_arr_size(list)) return fail(Errc::invalid, "no matching movie in available memory");
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during display observation");
		return out.print();
	}

	export enum class Report
	{
		state,
		relics,
		replay
	};
	export Status inspect(Source& source, Report kind)
	{
		auto r = reader(source);
		auto data = (!r && kind != Report::replay) ? Result<Registry>(std::unexpected(r.error())) : observe(source, r);
		Record out;
		Output root{out, out.root};
		root.adapter(r);
		if (kind == Report::replay)
		{
			if (!data) return std::unexpected(data.error());
			auto prior = yyjson_obj_get(source.document(), "snapshot");
			if (source.schema < 2 || !yyjson_is_arr(yyjson_obj_get(prior, "movies")))
				return fail(Errc::invalid, "expected a Warframe UI recording");
			root.text("report", source.report);
			root.number("schema", source.schema);
			root.number("captured_at_unix_ms", source.timestamp);
			if (auto id = source.identity()) out.put("identity", yyjson_val_mut_copy(out.doc, id));
			out.put("recorded_snapshot", yyjson_val_mut_copy(out.doc, prior));
			root.snapshot(source.pid, *data);
			auto memory = root.object("memory");
			memory.number("blocks", source.memory.capture().blocks.size());
			memory.number("bytes", source.memory.capture().data.size());
			memory.flag("truncated", source.memory.capture().truncated);
		}
		else source.describe(out);

		if (kind == Report::state)
		{
			root.probe("state", data,
				[&](Output n, Registry const& s)
				{
					n.snapshot(source.pid, s);
					if (typed(source)) n.object("metrics").stats(s);
				});
		}
		else root.relics(r, data);
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during UI observation");
		return out.print();
	}
} // namespace retinue::inspect::screens
