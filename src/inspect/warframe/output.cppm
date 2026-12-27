module;

#include <cstdint>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.warframe.output;
import retinue.inspect.output;
import retinue.warframe.builds;
import retinue.warframe.recording;
import retinue.warframe.layout;
import retinue.warframe.process;

namespace retinue::inspect
{
	namespace
	{
		using namespace warframe::layout;

		struct Object
		{
			yyjson_mut_doc* doc;
			yyjson_mut_val* node;
			Object child(char const* key) const
			{
				return {doc, yyjson_mut_obj_add_obj(doc, node, key)};
			}
			void fields(std::initializer_list<std::pair<char const*, std::uint32_t>> values) const
			{
				for (auto [k, v] : values) yyjson_mut_obj_add_uint(doc, node, k, v);
			}
			void table(char const* name, auto const& values) const
			{
				auto target = child(name);
				for (auto [key, value] : values)
					yyjson_mut_obj_add(
						target.node, yyjson_mut_strcpy(doc, std::to_string(key).c_str()), yyjson_mut_uint(doc, value));
			}
			void resources(Registry reg, Resources r) const
			{
				fields({{"global_registry_rva", reg.address}, {"global_registry_offset", reg.vector}});
				resources(r);
			}
			void resources(Resources r) const
			{
				child("resources")
					.fields({{"string_blocks_rva", r.blocks}, {"object_type_offset", r.type},
						{"object_holder_offset", r.holder}, {"parent_offset", r.parent},
						{"name_prefix_offset", r.prefix}, {"name_leaf_offset", r.leaf}});
			}
			void binding(char const* name, auto const& result, auto render) const
			{
				auto section = child(name);
				if (!result)
				{
					auto text = result.error().operation;
					yyjson_mut_obj_add_str(doc, section.node, "status", "unavailable");
					yyjson_mut_obj_add_strn(doc, section.node, "reason", text.data(), text.size());
				}
				else
				{
					yyjson_mut_obj_add_str(doc, section.node, "status", "available");
					render(section.child("bindings"), *result);
				}
			}
		};

		void describe(Object n, Account a)
		{
			n.fields({{"registry_rva", a.registry.address}, {"registry_offset", a.registry.vector},
				{"selector_rva", a.selector}, {"profiles_offset", a.profiles}, {"identity_slot", a.slot},
				{"seed_getter_rva", a.getter}, {"code_start", a.begin}, {"code_end", a.end},
				{a.packed ? "preferred_offset" : "platform_id_offset", a.preferred},
				{a.packed ? "alternate_offset" : "primary_id_offset", a.alternate}});
		}
		void describe(Object n, Http h)
		{
			n.fields({{"manager_rva", h.manager}});
			n.child("response").fields({{"queue_table", h.table}, {"item_base", h.item}, {"body", h.body}});
		}
		void describe(Object n, Inventory const& i)
		{
			n.resources(i.registry, i.resources);
			n.fields({{"profile_descriptor_rva", i.profile}, {"sync_offset", i.sync}, {"misc_offset", i.misc},
				{"recipes_offset", i.recipes}, {"pending_offset", i.pending}, {"count_mask", i.quantity.count_mask},
				{"count_rotation", i.quantity.rotation}, {"address_shift", i.quantity.shift}});
			if (i.quantity.mode != QuantityMode::negated) n.fields({{"check_mask", i.quantity.check_mask}});
			if (i.quantity.mode != QuantityMode::xor_address)
				yyjson_mut_obj_add_str(n.doc, n.node, "quantity_mode",
					i.quantity.mode == QuantityMode::negated ? "subtract_address_negated" : "subtract_address");
		}
		void describe(Object n, Equipment const& e)
		{
			n.resources(e.registry, e.resources);
			n.fields({{"store_manifest_descriptor_rva", e.items}, {"variant_manifest_descriptor_rva", e.variants},
				{"weapon_descriptor_rva", e.weapon}, {"game_time_rva", e.time}, {"game_rules_hash", e.registry.rules}});
			auto& s = e.store;
			n.child("store").fields({{"category", s.category}, {"resource", s.resource}, {"description", s.description},
				{"flags", s.flags}, {"exclusion", s.exclusion}, {"start", s.start}, {"expiry", s.expiry}});
			auto& m = e.manifests;
			n.child("manifests")
				.fields({{"store_vector", m.store}, {"store_stride", m.store_stride}, {"variant_vector", m.variants},
					{"variant_stride", m.variant_stride}, {"variant_modes", m.modes}});
		}
		void describe(Object n, Display const& d)
		{
			warframe::recording::display(n.doc, n.node, d);
		}
		void describe(Object n, Geometry const& g)
		{
			n.fields({{"matrix", g.matrix}, {"parent", g.parent}, {"parent_control", g.control}, {"name", g.name},
				{"alpha", g.alpha}, {"flags", g.flags}});
			n.table("leaf_definitions", g.leaves);
			n.table("definition_rects", g.rectangles);
		}
	} // namespace

	export void put_resources(Fields layout, warframe::layout::Resources resources)
	{
		Object{layout.doc(), layout.node}.resources(resources);
	}
	export void put_account(Fields layout, warframe::layout::Account const& account)
	{
		describe({layout.doc(), layout.node}, account);
	}

	export void put_display(yyjson_mut_doc* doc, yyjson_mut_val* node, warframe::layout::Display const& display)
	{
		describe({doc, node}, display);
	}

	export void put_geometry(yyjson_mut_doc* doc, yyjson_mut_val* node, warframe::layout::Geometry const& geometry)
	{
		describe({doc, node}, geometry);
	}

	export Status wf_adapters()
	{
		Record record;
		auto doc = record.doc;
		record.root = yyjson_mut_arr(doc);
		for (auto build : warframe::recorded)
		{
			auto value = yyjson_mut_arr_add_obj(doc, record.root);
			yyjson_mut_obj_add_strn(doc, value, "id", build.id.data(), build.id.size());
			yyjson_mut_obj_add_strn(doc, value, "executable_sha256", build.sha256.data(), build.sha256.size());
			yyjson_mut_arr_add_str(doc, yyjson_mut_obj_add_arr(doc, value, "domains"), "scaleform");
		}
		return record.print();
	}

	export Result<warframe::layout::Bindings> wf_layout(session::Executable const& file)
	{
		auto pe = image::Image::parse(file.bytes);
		if (!pe) return std::unexpected(pe.error());
		return warframe::layout::discover(*pe);
	}

	export Status wf_adapter(std::string const& exe)
	{
		auto file = session::read_executable(exe);
		if (!file) return std::unexpected(file.error());
		auto b = wf_layout(*file);
		if (!b) return std::unexpected(b.error());
		if (!file->unchanged(exe)) return fail(Errc::invalid, "game installation changed during inspection");
		Record record;
		auto& hash = file->identity.sha256;
		record.field("executable_sha256", hash.c_str());
		if (auto build = warframe::resolve(hash))
			yyjson_mut_obj_add_strn(record.doc, record.root, "scaleform_adapter", build->id.data(), build->id.size());
		else yyjson_mut_obj_add_null(record.doc, record.root, "scaleform_adapter");
		Object out{record.doc, record.root};
		auto write = [](Object node, auto const& binding)
		{
			describe(node, binding);
		};
		out.binding("account", b->account, write);
		out.binding("http", b->http, write);
		out.binding("inventory", b->inventory, write);
		out.binding("metadata", b->equipment, write);
		out.binding("scaleform", b->display, write);
		out.binding("scaleform_geometry", b->geometry, write);
		return record.print();
	}
} // namespace retinue::inspect
