module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.warframe.recording;
export import retinue.warframe.ui;
export import retinue.recording;
export import retinue.document;

export namespace retinue::warframe::recording
{
	using namespace warframe::ui;

	constexpr unsigned max_blocks = 65536;
	constexpr unsigned block_size = 512;
	constexpr unsigned per_root = 1024;
	constexpr unsigned depth_limit = 6;
	constexpr unsigned fanout = 48;

	void display(yyjson_mut_doc* doc, yyjson_mut_val* node, Display const& d)
	{
		auto field = [&](char const* name, std::uint32_t v)
		{
			yyjson_mut_obj_add_uint(doc, node, name, v);
		};
		field("registry_vector_rva", d.registry);
		field("flash_instance_type_rva", d.descriptor);
		field("flash_instance_vtable_rva", d.vtable);
		field("root_vtable_rva", d.root.primary);
		field("root_secondary_vtable_rva", d.root.secondary);
		field("container_vtable_rva", d.container.primary);
		field("container_secondary_vtable_rva", d.container.secondary);
		field("text_vtable_rva", d.text.primary);
		field("text_secondary_vtable_rva", d.text.secondary);
		if (d.tagged)
		{
			field("children_offset", d.children);
			field("label_string_offset", d.label);
		}
		if (d.name) field("instance_name_offset", *d.name);
		else yyjson_mut_obj_add_null(doc, node, "instance_name_offset");
	}

	void movie(json::Object row, Movie const& m)
	{
		row.number("record_address", m.record);
		row.number("path_address", m.label);
		row.text("path", m.path);
		row.number("width", m.width);
		row.number("height", m.height);
		yyjson_mut_obj_add_real(row.doc(), row.node, "scale_x", m.scale_x);
		yyjson_mut_obj_add_real(row.doc(), row.node, "scale_y", m.scale_y);
	}
	void snapshot(json::Object out, pid_t pid, Registry const& data)
	{
		auto n = out.object("snapshot");
		n.number("pid", pid);
		auto list = n.array("movies");
		for (auto& m : data.movies) movie(n.add(list), m);
	}

	struct Evidence
	{
		Registry data;
		std::map<Address, unsigned> depths;
		bool exact{}, partial{};
	};

	void details(json::Object scan, Reader const& r, Registry const& registry)
	{
		scan.text("method", "typed_reads");
		auto stats = scan.object("registry");
		stats.number("registry_entries", registry.entries);
		stats.number("flash_candidates", registry.candidates);
		stats.number("registry_bytes", registry.entries * 16);
		stats.number("total_ms", registry.ms);
		auto items = scan.array("movies");
		std::vector<Movie const*> sorted;
		for (auto& m : registry.movies) sorted.push_back(&m);
		std::ranges::stable_sort(
			sorted, {}, [](Movie const* m) { return m->path == reward_path    ? 0 :
			                                        m->path == selection_path ? 1 :
			                                                                    2; });
		for (auto m : sorted)
		{
			auto row = scan.add(items);
			row.text("path", m->path);
			row.number("record_address", m->record);
			auto result = r.objects(*m, 4096, 10000);
			if (!result)
			{
				row.text("status", "unavailable");
				row.text("reason", result.error().operation);
				continue;
			}
			auto incomplete = std::ranges::count(result->items, false, &Text::terminated);
			row.text("status", "retained");
			row.flag("complete", !result->truncated && !incomplete);
			row.number("text_objects", result->items.size());
			row.number("incomplete_texts", incomplete);
			row.flag("truncated", result->truncated);
		}
	}

	Result<Evidence> observe(Observation& memory, Reader const& reader, json::Object scan)
	{
		memory.start_recording(max_blocks);
		auto registry = reader.registry();
		if (!registry) return std::unexpected(registry.error());
		details(scan, reader, *registry);
		return Evidence{std::move(*registry), {}, true, false};
	}

	void index(json::Object n, Evidence const& evidence, Observation const& memory, bool truncated)
	{
		auto& recording = memory.recorded();
		n.text("file", "scaleform-memory.bin");
		n.flag("typed_reads", evidence.exact);
		n.number("block_size", evidence.exact ? 0 : block_size);
		n.number("max_depth", evidence.exact ? 0 : depth_limit);
		n.number("max_blocks", max_blocks);
		n.number("max_blocks_per_root", evidence.exact ? 0 : per_root);
		n.number("max_children_per_block", evidence.exact ? 0 : fanout);
		n.number("bytes", recording.data.size());
		n.flag("truncated", truncated);
		auto roots = n.array("roots");
		for (auto& m : evidence.data.movies)
		{
			auto node = n.add(roots);
			node.text("path", m.path);
			node.number("record_address", m.record);
			node.number("path_address", m.label);
		}
		auto blocks = n.array("blocks");
		for (auto& b : recording.blocks)
		{
			auto region = memory.mapping(b.address, 1);
			auto node = n.add(blocks);
			node.number("address", b.address);
			node.number("length", b.size);
			node.number("file_offset", b.offset);
			auto position = evidence.depths.find(b.address);
			node.number("depth", position == evidence.depths.end() ? 0 : position->second);
			node.text("permissions", region->permissions);
			node.text("region", region->path);
		}
	}

	Status finish(json::Object root, pid_t pid, Observation const& memory, Evidence const& data)
	{
		if (memory.recorded().data.empty()) return fail(Errc::invalid, "no UI evidence available");
		if (memory.limits().cancel.stop_requested() || memory.elapsed() >= memory.limits().duration)
			return fail(Errc::cancelled, "UI capture deadline exceeded");
		snapshot(root, pid, data.data);
		root.number("duration_ms", memory.elapsed().count());
		index(root.object("memory"), data, memory,
			data.partial || memory.recorded().truncated || memory.capture().truncated);
		return {};
	}
} // namespace retinue::warframe::recording
