module;
#include <algorithm>
#include <array>
#include <cstdlib>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.planner.service;
import retinue.operations;
import retinue.compute;
import retinue.daemon.warframe.catalog;

namespace retinue::service::forma
{
	namespace
	{
		using Value = yyjson_val*;
		Value get(Value row, char const* key)
		{
			return yyjson_obj_get(row, key);
		}
		std::string text(Value value)
		{
			if (!yyjson_is_str(value) || yyjson_get_len(value) > 1024) return {};
			std::string s(yyjson_get_str(value), yyjson_get_len(value));
			return s.contains('\0') ? std::string{} : s;
		}
		std::string field(Value row, char const* key)
		{
			return text(get(row, key));
		}
		bool flag(Value row, char const* key)
		{
			return yyjson_is_true(get(row, key));
		}
		std::optional<unsigned> number(Value row, char const* key, unsigned limit = 512)
		{
			auto* v = get(row, key);
			if (!yyjson_is_uint(v) || yyjson_get_uint(v) > limit) return {};
			return unsigned(yyjson_get_uint(v));
		}
		std::string polarity(Value v)
		{
			if (!yyjson_is_uint(v)) return text(v);
			static constexpr std::array values = {
				"none", "madurai", "vazarin", "naramon", "zenurik", "penjaga", "unknown", "unairu", "umbral", "omni"};
			auto i = yyjson_get_uint(v);
			return i < values.size() ? values[i] : "unknown";
		}

		struct Topology
		{
			std::map<unsigned, std::string> positions;
			std::map<std::string, std::string> roles, polarities;
			bool weapon{}, preserve{};

			bool resolve(FormaLoadout& input, Value baseline, Value options)
			{
				auto* topology = get(baseline, "topology");
				auto type = field(topology, "layout_class");
				if (type.empty()) type = field(baseline, "class");
				weapon = type == "primary" || type == "secondary" || type == "melee" || type == "archgun" ||
				         type == "archmelee" || type == "exalted" || type == "companion_weapon" || type == "amp";
				preserve = flag(options, "preserve_source_slots") || type == "companion" || type == "parazon";
				auto entries = yyjson_arr_iter_with(get(baseline, "effective_polarities"));
				while (auto* row = yyjson_arr_iter_next(&entries))
				{
					auto pol = polarity(get(row, "polarity"));
					if (pol.empty() || !polarities.emplace(field(row, "slot_id"), pol).second) return false;
				}
				auto parts = yyjson_arr_iter_with(get(topology, "regions"));
				while (auto* region = yyjson_arr_iter_next(&parts))
				{
					auto slots = yyjson_arr_iter_with(get(region, "slots"));
					while (auto* row = yyjson_arr_iter_next(&slots))
					{
						auto id = field(row, "id"), role = field(row, "role");
						if (id.empty() || id.size() > 128 || roles.size() >= 128 || !roles.emplace(id, role).second)
							return false;
						if (auto pos = number(row, "player_index"); pos && !positions.emplace(*pos, id).second)
							return false;
						if (!flag(row, "planner")) continue;
						bool locked = role == "stance" || yyjson_is_false(get(row, "unlocked"));
						auto match = polarities.find(id);
						input.slots.emplace_back(id, role, match == polarities.end() ? "none" : match->second, locked);
					}
				}
				return !input.slots.empty() && input.slots.size() <= 12;
			}
		};

		std::string member(Snapshot& state, Topology const& topology, Value row)
		{
			auto kind = field(row, "kind");
			bool player = kind == "player_config";
			if (!player && kind != "source_revision") return "Unknown build member source";
			auto* snapshot = get(row, "snapshot");
			auto* mods =
				player ? get(get(snapshot, "config"), "upgrade_slots") : get(get(snapshot, "presentation"), "upgrades");
			if (!yyjson_is_arr(mods)) return "Missing loadout snapshot";
			auto& build = state.input.members.emplace_back();
			build.id = field(row, "id");
			build.title = field(row, "name");
			auto* overrides = get(get(snapshot, "config"), "ability_override");
			if (yyjson_is_obj(overrides))
			{
				auto ability = field(overrides, "Ability");
				if (ability.empty() || !number(overrides, "Index", 3)) return "Invalid ability overrides";
				build.ability_override.push_back(std::move(ability));
			}
			else
			{
				auto abilities = yyjson_arr_iter_with(overrides);
				while (auto* ability = yyjson_arr_iter_next(&abilities))
				{
					if (build.ability_override.size() >= 16) return "Invalid ability overrides";
					build.ability_override.push_back(text(ability));
				}
			}
			if (build.id.empty() || build.id.size() > 512 || yyjson_arr_size(mods) > 128) return "Invalid member";
			bool preserve = topology.preserve;
			auto it = yyjson_arr_iter_with(mods);
			while (auto* item = yyjson_arr_iter_next(&it))
			{
				std::string slot;
				if (player)
				{
					auto index = number(item, "slot");
					if (!index) return "Missing loadout position";
					auto pos = topology.positions.find(*index);
					if (pos == topology.positions.end()) return "Unknown loadout position";
					slot = pos->second;
				}
				else slot = field(item, "topology_slot");
				auto role = topology.roles.find(slot);
				if (role == topology.roles.end()) return "Unknown equipment slot";
				if (!player && (role->second == "arcane") != (field(item, "kind") == "arcane"))
					return "Incompatible mod type";
				auto name = field(item, "name");
				if (name.empty()) name = field(item, player ? "item_type" : "canonical_id");
				if (role->second == "arcane")
				{
					if (name.empty() || build.arcanes.size() >= 16) return "Invalid arcane";
					build.arcanes.emplace_back(name, number(item, "rank", 128));
					continue;
				}
				if (field(item, "mod_variant") == "riven" && !number(item, "cost"))
					return "A Riven needs its individual drain and polarity";
				auto& mod = build.mods.emplace_back();
				mod.slot = slot;
				mod.polarity = polarity(get(item, player ? "polarity" : "mod_polarity"));
				auto drain = number(item, "cost"), rank = number(item, "rank", 128);
				mod.name = std::move(name);
				mod.rank = rank;
				if (!drain && rank)
				{
					auto* base = get(item, "base_drain");
					if (yyjson_is_int(base) && yyjson_get_sint(base) >= -512 && yyjson_get_sint(base) <= 512)
						drain = unsigned(std::abs(int(yyjson_get_sint(base)))) + *rank;
				}
				if (!drain || mod.polarity.empty())
				{
					auto id = field(item, "canonical_id");
					if (id.empty()) id = field(item, "item_type");
					if (id.empty() || (!drain && !rank)) return "Missing mod identity or rank";
					state.missing.emplace_back(state.input.members.size() - 1, build.mods.size() - 1, id, rank, !drain);
				}
				if (drain) mod.drain = *drain;
				if (role->second != "mod" || !topology.weapon || preserve) continue;
				auto* elements = get(item, "elemental_types");
				// Older snapshots have no element metadata. Preserve the whole weapon order in that case.
				if (!yyjson_is_arr(elements))
				{
					preserve = true;
					continue;
				}
				if (yyjson_arr_size(elements) > 4) return "Invalid elemental effects";
				auto values = yyjson_arr_iter_with(elements);
				while (auto* v = yyjson_arr_iter_next(&values)) mod.elements.push_back(text(v));
			}
			if (preserve)
				for (auto& m : build.mods)
				{
					m.fixed = true;
					m.elements.clear();
				}
			return {};
		}

		FormaPlan incomplete(std::string message)
		{
			FormaPlan plan;
			plan.detail = std::move(message);
			return plan;
		}
	} // namespace

	std::string instance_id(Builds::Group const& group)
	{
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(group.document.data(), group.document.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* baseline = get(root, "baseline");
		if (field(baseline, "definition_id") != group.definition) return {};
		auto id = field(baseline, "instance_id");
		return id.empty() ? field(root, "instance_id") : id;
	}

	Snapshot decode(Builds::Group const& group, std::string const& target)
	{
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(group.document.data(), group.document.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* options = get(root, "options");
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> owned(
			target.empty() ? nullptr : yyjson_read(target.data(), target.size(), 0), yyjson_doc_free);
		auto* baseline = target.empty() ? get(root, "baseline") : yyjson_doc_get_root(owned.get());
		auto* rows = get(root, "members");
		Snapshot state;
		auto& input = state.input;
		input.item = group.name;
		Topology topology;
		if (!yyjson_is_obj(baseline) || field(baseline, "definition_id") != group.definition)
			state.error = "Missing or incompatible equipment baseline";
		else if (!yyjson_arr_size(rows) || yyjson_arr_size(rows) > 32)
			state.error = "The planner needs between 1 and 32 builds";
		else if (!topology.resolve(input, baseline, options)) state.error = "Missing or invalid slot topology";
		if (!state.error.empty()) return state;
		input.capacity = number(baseline, "capacity", 256).value_or(0);
		if (flag(get(baseline, "features"), "double_capacity")) input.capacity *= 2;
		input.needs_unlock = number(baseline, "forma_count", 65535) == 0;
		input.allow_omni = flag(options, "allow_omni");
		input.allow_umbral = flag(options, "allow_umbral_forma");
		input.prefer_omni = flag(options, "prefer_omni");
		if (auto* limit = get(options, "max_forma"); limit && !yyjson_is_null(limit))
		{
			input.max_cost = number(options, "max_forma", 65535);
			if (!input.max_cost)
			{
				state.error = "Invalid Forma budget";
				return state;
			}
		}
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			state.error = member(state, topology, row);
			if (!state.error.empty()) break;
		}
		return state;
	}

	FormaPlan saved(compute::Team& team, Snapshot const& state, ModPin const& mods)
	{
		if (!state.error.empty()) return incomplete(state.error);
		std::optional<FormaLoadout> resolved;
		if (!state.missing.empty()) resolved = state.input;
		for (auto& missing : state.missing)
		{
			if (!mods) return incomplete("Missing mod catalog");
			auto it = mods->entries.find(missing.id);
			if (it == mods->entries.end()) return incomplete("No catalog entry for " + missing.id);
			auto& row = it->second;
			auto& mod = resolved->members[missing.member].mods[missing.mod];
			if (mod.name == missing.id && !row.name.empty()) mod.name = row.name;
			if (row.limit && missing.rank && *missing.rank > *row.limit)
				return incomplete("Invalid rank for " + missing.id);
			if (missing.drain)
			{
				if (!row.base || !missing.rank) return incomplete("Missing drain for " + missing.id);
				mod.drain = unsigned(std::abs(*row.base)) + *missing.rank;
			}
			if (mod.polarity.empty()) mod.polarity = row.polarity;
		}
		auto plan = solve(team, resolved ? *resolved : state.input);
		if (!plan) return incomplete("Invalid slot, capacity or polarity evidence");
		return std::get<FormaPlan>(std::move(*plan));
	}
} // namespace retinue::service::forma
