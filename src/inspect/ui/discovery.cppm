module;

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.ui.discovery;
export import retinue.warframe.ui;
export import retinue.inspect.memory.ranges;
import retinue.inspect.warframe.output;
import retinue.inspect.files;
import retinue.warframe.builds;

namespace retinue::inspect::screens
{
	using namespace warframe::ui;
	using memory::Source;
	using namespace std::chrono;

	export Result<Display> archived(yyjson_val* object)
	{
		auto field = [&](char const* key)
		{
			auto value = capture::number(object, key).value_or(0);
			return std::uint32_t(value > UINT32_MAX ? 0 : value);
		};
		auto instance = yyjson_obj_get(object, "instance_name_offset");
		Display d{field("registry_vector_rva"), field("flash_instance_type_rva"), field("flash_instance_vtable_rva"),
			{field("root_vtable_rva"), field("root_secondary_vtable_rva")},
			{field("container_vtable_rva"), field("container_secondary_vtable_rva")},
			{field("text_vtable_rva"), field("text_secondary_vtable_rva")}, {}, 0x130, 0x190, false};
		// Older sparse recordings end at the pointer, before the string tag.
		if (yyjson_obj_get(object, "children_offset") || yyjson_obj_get(object, "label_string_offset"))
		{
			d.children = field("children_offset");
			d.label = field("label_string_offset");
			d.tagged = true;
		}
		if (!instance) d.name = 0xc8;
		else if (!yyjson_is_null(instance)) d.name = field("instance_name_offset");
		if (auto ok = validate(d); !ok) return std::unexpected(ok.error());
		return d;
	}

	export Result<warframe::layout::Bindings> live_layout(Source const& source)
	{
		if (!source.game) return fail(Errc::invalid, "expected a live session");
		auto file = source.verified_file();
		if (!file) return std::unexpected(file.error());
		return wf_layout(*file);
	}

	namespace
	{
		Result<Display> bindings(Source const& source)
		{
			if (!source.game)
			{
				auto recorded = yyjson_obj_get(source.document(), "scaleform");
				if (recorded && !yyjson_is_null(recorded)) return archived(recorded);
				auto exe = yyjson_obj_get(source.identity(), "executable");
				auto sha = files::string(yyjson_obj_get(exe, "sha256"));
				if (sha.size() == 64 && warframe::resolve(sha))
					return Display{0x028a5410, 0x0294e130, 0x022200f8, {0x022244b8, 0x02224580},
						{0x02225588, 0x02225878}, {0x022277d8, 0x02227ac0}, 0xc8, 0x130, 0x190, false};
				return fail(Errc::invalid, "capture has no recorded display bindings for this image");
			}
			auto result = live_layout(source);
			if (!result) return std::unexpected(result.error());
			return result->display;
		}
	} // namespace

	export Result<Reader> reader(Source& source, Display display)
	{
		auto base = source.image_base();
		if (!base) return std::unexpected(base.error());
		return Reader{source.memory, *base, display};
	}

	export Result<Reader> reader(Source& source)
	{
		auto layout = bindings(source);
		if (!layout) return std::unexpected(layout.error());
		return reader(source, *layout);
	}

	export bool typed(Source const& source)
	{
		return source.game ||
		       yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(source.document(), "memory"), "typed_reads"));
	}

	export struct Discovery
	{
		Registry registry;
		std::size_t regions{}, bytes{}, paths{};
		std::uint64_t paths_ms{}, records_ms{};
	};

	export struct Chunks
	{
		Observation& memory;
		std::span<memory::Slice const> ranges;
		static constexpr unsigned chunk = 4u << 20;
		std::vector<char> buffer = std::vector<char>(chunk + 1024);
		Status pass(unsigned overlap, auto inspect)
		{
			if (overlap > 1024) return fail(Errc::invalid, "excessive scan overlap");
			for (auto range : ranges)
			{
				std::size_t tail = 0;
				for (auto p = range.start; p < range.end;)
				{
					auto n = std::min<Address>(chunk, range.end - p);
					auto bytes = std::span(buffer).subspan(tail, n);
					if (auto ok = memory.read(p, bytes); !ok) return ok;
					std::string_view view(buffer.data(), tail + n);
					if (auto ok = inspect(p - tail, view, *range.region); !ok) return ok;
					tail = std::min<std::size_t>(overlap, view.size());
					std::memmove(buffer.data(), view.data() + view.size() - tail, tail);
					p += n;
				}
			}
			return {};
		}
	};

	// Recovery for incomplete UI archives. No path in the companion calls this.
	export Result<Discovery> discover(Source& source)
	{
		auto ranges = memory::Selection{}.select(source);
		auto& memory = source.memory;
		auto start = steady_clock::now();
		Discovery report;
		report.regions = ranges.size();
		for (auto& range : ranges) report.bytes += range.size();
		Chunks chunks{memory, ranges};
		std::map<Address, std::string> paths;
		std::bitset<65536> suffixes;
		auto found = chunks.pass(511,
			[&](Address base, std::string_view data, session::Mapping const&) -> Status
			{
				for (auto p = data.find(movie_prefix); p != data.npos; p = data.find(movie_prefix, p + 1))
				{
					auto label = data.substr(p, 512);
					auto end = label.find('\0');
					if (end == label.npos || !movie_path(label.substr(0, end))) continue;
					suffixes.set((base + p) & 65535);
					paths.emplace(base + p, label.substr(0, end));
					if (paths.size() > 65536) return fail(Errc::invalid, "movie path limit exceeded");
				}
				return {};
			});
		if (!found) return std::unexpected(found.error());
		auto mid = steady_clock::now();
		report.paths_ms = duration_cast<milliseconds>(mid - start).count();
		report.paths = paths.size();
		if (!paths.empty())
		{
			auto records = chunks.pass(7,
				[&](Address base, std::string_view data, session::Mapping const&) -> Status
				{
					for (std::size_t i = (8 - base % 8) % 8; i + 8 <= data.size(); i += 8)
					{
						Address label;
						std::memcpy(&label, data.data() + i, 8);
						if (!suffixes[label & 65535] || base + i < 0x60) continue;
						auto it = paths.find(label);
						if (it == paths.end()) continue;
						auto item = movie(memory, base + i - 0x60, label, it->second);
						if (item) report.registry.movies.push_back(std::move(*item));
						if (report.registry.movies.size() > 4096) return fail(Errc::invalid, "movie limit exceeded");
					}
					return {};
				});
			if (!records) return std::unexpected(records.error());
		}
		auto end = steady_clock::now();
		report.records_ms = duration_cast<milliseconds>(end - mid).count();
		report.registry.ms = duration_cast<milliseconds>(end - start).count();
		return report;
	}

	export Result<Registry> observe(Source& source, Result<Reader> const& r)
	{
		if (typed(source))
		{
			if (!r) return std::unexpected(r.error());
			return r->registry();
		}
		auto broad = discover(source);
		if (!broad) return std::unexpected(broad.error());
		return std::move(broad->registry);
	}
} // namespace retinue::inspect::screens
