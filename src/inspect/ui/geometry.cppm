module;

#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.ui.geometry;
import retinue.inspect.ui.output;
import retinue.inspect.warframe.output;
import retinue.inspect.files;

namespace retinue::inspect::screens
{
	namespace
	{
		using namespace warframe::ui;
		using namespace std::chrono;
		using memory::Source;
		using warframe::layout::Geometry;

		struct Projection
		{
			Display display;
			Geometry fields;
			std::string hash;
			bool consistent;
		};

		Result<Projection> projection(Source const& source)
		{
			if (source.game)
			{
				auto layouts = live_layout(source);
				if (!layouts) return std::unexpected(layouts.error());
				if (!layouts->display) return std::unexpected(layouts->display.error());
				if (!layouts->geometry) return std::unexpected(layouts->geometry.error());
				return Projection{*layouts->display, std::move(*layouts->geometry), source.executable->sha256, true};
			}
			auto path = std::filesystem::path(source.report).parent_path() / "display-bindings.json";
			auto bytes = capture::read(path, 64 << 10);
			if (!bytes) return std::unexpected(bytes.error());
			auto manifest = files::json(*bytes);
			if (!manifest) return fail(Errc::decode, "invalid display bindings recording");
			auto root = yyjson_doc_get_root(manifest.get());
			auto exe = yyjson_obj_get(source.identity(), "executable");
			auto hash = files::string(yyjson_obj_get(exe, "sha256"));
			auto consistent = yyjson_obj_get(root, "acquisition_consistent");
			if (capture::number(root, "schema") != 1 || !yyjson_is_bool(consistent) || hash.size() != 64 ||
				files::string(yyjson_obj_get(root, "executable_sha256")) != hash)
				return fail(Errc::decode, "display bindings do not match capture identity");
			auto d = archived(yyjson_obj_get(root, "display"));
			if (!d) return std::unexpected(d.error());
			auto object = yyjson_obj_get(root, "geometry");
			auto offset = [object](char const* name)
			{
				auto n = capture::number(object, name).value_or(UINT32_MAX);
				return n >= UINT32_MAX ? UINT32_MAX : std::uint32_t(n);
			};
			auto table = [&](char const* name, auto& out)
			{
				auto fields = yyjson_obj_get(object, name);
				if (!yyjson_is_obj(fields) || yyjson_obj_size(fields) > 128) return false;
				size_t i, count;
				yyjson_val *k, *v;
				yyjson_obj_foreach(fields, i, count, k, v)
				{
					auto key = files::string(k);
					std::uint32_t rva{};
					auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), rva);
					if (error != std::errc{} || end != key.data() + key.size() || !yyjson_is_uint(v) ||
						yyjson_get_uint(v) > UINT32_MAX || !out.emplace(rva, yyjson_get_uint(v)).second)
						return false;
				}
				return true;
			};
			Geometry g{offset("matrix"), offset("parent"), offset("parent_control"), offset("name"), offset("alpha"),
				offset("flags"), {}, {}};
			if (!table("leaf_definitions", g.leaves) || !table("definition_rects", g.rectangles))
				return fail(Errc::decode, "invalid display definition tables");
			if (auto ok = validate(g); !ok) return std::unexpected(ok.error());
			return Projection{*d, std::move(g), std::string(hash), yyjson_get_bool(consistent)};
		}

		Status save(Source& source, Projection const& data, std::string const& path, std::uint64_t time)
		{
			Record fields;
			Output info{fields, fields.root};
			info.number("schema", 1);
			info.text("executable_sha256", data.hash);
			info.flag("acquisition_consistent", data.consistent && !source.memory.recorded().truncated);
			put_display(fields.doc, info.object("display").node, data.display);
			put_geometry(fields.doc, info.object("geometry").node, data.fields);
			files::JsonText json(yyjson_mut_val_write(fields.root, 0, nullptr), std::free);
			if (!json) return fail(Errc::decode, "serialize display bindings");
			Record manifest;
			source.describe(manifest);
			return capture::publish(path, source.memory, manifest, time, source.memory.capture().truncated,
				"display-bindings.json", json.get());
		}

		void bounds(Output n, char const* key, Bounds const& rect)
		{
			auto list = n.array(key);
			for (auto c : rect) yyjson_mut_arr_add_real(n.doc(), list, c);
		}

		void tree(Output n, Movie const& movie, Tree const& tree)
		{
			n.object("movie").movie(movie);
			n.number("unrecognized_objects", tree.unknown);
			n.flag("consistent", tree.consistent);
			n.number("total_ms", tree.ms);
			auto items = n.array("nodes");
			for (auto& node : tree.nodes)
			{
				auto row = n.add(items);
				row.number("address", node.address);
				row.text("kind", node.kind);
				row.text("name", node.name);
				row.number("parent", node.parent);
				auto children = row.array("children");
				for (auto child : node.children) yyjson_mut_arr_add_uint(n.doc(), children, child);
				if (node.text) row.text("text", *node.text);
				else yyjson_mut_obj_add_null(n.doc(), row.node, "text");
				row.flag("visible", node.visible);
				if (node.alpha) yyjson_mut_obj_add_real(n.doc(), row.node, "alpha", *node.alpha);
				else yyjson_mut_obj_add_null(n.doc(), row.node, "alpha");
				if (node.bounds) bounds(row, "screen_bounds", *node.bounds);
				else yyjson_mut_obj_add_null(n.doc(), row.node, "screen_bounds");
				if (!node.unavailable.empty()) row.text("unavailable", node.unavailable);
				else yyjson_mut_obj_add_null(n.doc(), row.node, "unavailable");
			}
		}

		void kiosk(Output n, KioskState const& state, std::uint64_t us)
		{
			n.flag("kiosk_open", state.open);
			n.number("total_us", us);
			if (!state.hover)
			{
				yyjson_mut_obj_add_null(n.doc(), n.node, "hover");
				return;
			}
			auto& item = *state.hover;
			auto hover = n.object("hover");
			hover.text("title", item.title);
			hover.number("ducats", item.ducats);
			auto viewport = hover.array("viewport");
			yyjson_mut_arr_add_uint(n.doc(), viewport, item.width);
			yyjson_mut_arr_add_uint(n.doc(), viewport, item.height);
			bounds(hover, "panel", item.panel);
			bounds(hover, "price_label", item.price);
			yyjson_mut_obj_add_real(n.doc(), hover.node, "scale", item.scale);
		}
	} // namespace

	export Status geometry(memory::Source& source, std::string_view filter, unsigned limit, std::string const& output)
	{
		auto data = projection(source);
		if (!data) return std::unexpected(data.error());
		auto r = reader(source, data->display);
		if (!r) return std::unexpected(r.error());
		if (!output.empty()) source.memory.start_recording(65536);
		auto time = source.game ? duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count() :
		                          source.timestamp;
		Record out;
		source.describe(out);
		Output root{out, out.root};
		if (filter.empty())
		{
			auto start = steady_clock::now();
			auto current = [&]() -> Result<KioskState>
			{
				if (!data->consistent) return fail(Errc::decode, "display capture was inconsistent at acquisition");
				auto movies = r->registry();
				if (!movies) return std::unexpected(movies.error());
				return Kiosk{}.observe(*r, data->fields, *movies);
			}();
			data->consistent &= current.has_value();
			auto us = duration_cast<microseconds>(steady_clock::now() - start).count();
			root.probe("state", current, [&](Output n, KioskState const& v) { kiosk(n, v, us); });
		}
		else
		{
			auto registry = r->registry();
			if (!registry) return std::unexpected(registry.error());
			auto list = root.array("movies");
			auto original = data->consistent;
			for (auto& movie : registry->movies)
			{
				if (!movie.path.contains(filter)) continue;
				auto result = r->tree(movie, data->fields, limit);
				if (result) result->consistent &= original;
				data->consistent &= result && result->consistent;
				auto row = root.add(list);
				row.object("movie").movie(movie);
				row.probe(result, [&](Output n, Tree const& value) { tree(n, movie, value); });
			}
			if (!yyjson_mut_arr_size(list)) return fail(Errc::invalid, "no matching movie in the registry");
		}
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during display observation");
		if (!output.empty())
		{
			if (auto ok = save(source, *data, output, time); !ok) return ok;
		}
		return out.print();
	}
} // namespace retinue::inspect::screens
