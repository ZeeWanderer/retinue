module;

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <yyjson.h>

export module retinue.inspect.poe2.output;
import retinue.poe2.layout;
import retinue.poe2.process;
import retinue.inspect.output;

namespace retinue::inspect
{
	export Result<poe2::Layout> poe_layout(session::Executable const& file)
	{
		return poe2::discover(file.bytes, file.identity.sha256);
	}

	namespace
	{
		using Node = yyjson_mut_val;
		using Doc = yyjson_mut_doc;

		void field(Doc* doc, Node* parent, char const* name, auto const& result, auto write)
		{
			auto value = yyjson_mut_obj_add_obj(doc, parent, name);
			if (result)
			{
				write(yyjson_mut_obj_add_obj(doc, value, "Ok"), *result);
			}
			else
			{
				auto detail = result.error().operation;
				yyjson_mut_obj_add_strn(doc, value, "Err", detail.data(), detail.size());
			}
		}

		void offset(Doc* doc, Node* parent, char const* name, Result<poe2::Offset> const& result)
		{
			auto value = yyjson_mut_obj_add_obj(doc, parent, name);
			if (result) yyjson_mut_obj_add_uint(doc, value, "Ok", *result);
			else
			{
				auto detail = result.error().operation;
				yyjson_mut_obj_add_strn(doc, value, "Err", detail.data(), detail.size());
			}
		}

	} // namespace

	export void put_layout(yyjson_mut_doc* doc, yyjson_mut_val* root, poe2::Layout const& layout)
	{
		yyjson_mut_obj_add_uint(doc, root, "root_rva", layout.root);
		yyjson_mut_obj_add_uint(doc, root, "ingame_data_offset", layout.ingame);
		auto getters = yyjson_mut_obj_add_obj(doc, root, "component_getters");
		for (auto const& [rva, name] : layout.getters)
		{
			yyjson_mut_obj_add(
				getters, yyjson_mut_strcpy(doc, std::to_string(rva).c_str()), yyjson_mut_str(doc, name.c_str()));
		}
		field(doc, root, "area", layout.area,
			[doc](Node* n, poe2::Area area)
			{
				yyjson_mut_obj_add_uint(doc, n, "zone", area.zone);
				yyjson_mut_obj_add_uint(doc, n, "change_key", area.change_key);
			});
		offset(doc, root, "local_entities_offset", layout.local);
		field(doc, root, "player", layout.player,
			[doc](Node* n, poe2::Player const& player)
			{
				yyjson_mut_obj_add_uint(doc, n, "name", player.name);
				yyjson_mut_obj_add_uint(doc, n, "level", player.level);
				offset(doc, n, "experience", player.experience);
			});
		field(doc, root, "gold", layout.gold,
			[doc](Node* n, poe2::Gold gold)
			{
				yyjson_mut_obj_add_uint(doc, n, "server_offset", gold.server);
				yyjson_mut_obj_add_uint(doc, n, "data_offset", gold.data);
				yyjson_mut_obj_add_uint(doc, n, "value_offset", gold.value);
			});
		field(doc, root, "panels", layout.panels,
			[doc](Node* n, poe2::Panels const& panels)
			{
				yyjson_mut_obj_add_uint(doc, n, "root_rva", panels.root);
				yyjson_mut_obj_add_uint(doc, n, "flags_offset", panels.flags);
				auto slots = yyjson_mut_obj_add_obj(doc, n, "slots");
				for (auto const& [name, binding] : panels.slots)
				{
					auto slot = yyjson_mut_obj_add_obj(doc, slots, name.c_str());
					yyjson_mut_obj_add_uint(doc, slot, "offset", binding.offset);
					yyjson_mut_obj_add_uint(doc, slot, "vtable_rva", binding.type);
				}
			});
		field(doc, root, "social", layout.social,
			[doc](Node* n, poe2::Social s)
			{
				yyjson_mut_obj_add_uint(doc, n, "server_offset", s.server);
				yyjson_mut_obj_add_uint(doc, n, "records_offset", s.records);
				yyjson_mut_obj_add_uint(doc, n, "party_offset", s.party);
				yyjson_mut_obj_add_uint(doc, n, "record_stride", s.stride);
				yyjson_mut_obj_add_uint(doc, n, "online_offset", s.online);
			});
		field(doc, root, "entities", layout.entities,
			[doc](Node* n, poe2::Entities e)
			{
				yyjson_mut_obj_add_uint(doc, n, "tree_offset", e.tree);
				yyjson_mut_obj_add_uint(doc, n, "id_offset", e.id);
			});
		yyjson_mut_obj_add_uint(doc, root, "image_size", layout.size);
		yyjson_mut_obj_add_str(doc, root, "image_sha256", layout.sha256.c_str());
	}

	export Status poe_adapter(std::string const& exe)
	{
		auto location = session::locate(poe2::distribution(), exe);
		if (!location) return std::unexpected(location.error());
		auto file = session::read_executable(location->file);
		if (!file) return std::unexpected(file.error());
		auto layout = poe_layout(*file);
		if (!layout) return std::unexpected(layout.error());
		if (!file->unchanged(location->file)) return fail(Errc::invalid, "game installation changed during inspection");
		Record record;
		put_layout(record.doc, record.root, *layout);
		return record.print();
	}
} // namespace retinue::inspect
