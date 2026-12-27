module;
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.stats.service;
import retinue.operations;
import retinue.protocol.warframe.stats_config;
import retinue.daemon.warframe.projections;

namespace retinue::service::stats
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
			std::string result(yyjson_get_str(value), yyjson_get_len(value));
			return result.contains('\0') ? std::string{} : result;
		}
		std::optional<unsigned> number(Value row, char const* key, unsigned max)
		{
			auto* value = get(row, key);
			if (!yyjson_is_uint(value) || yyjson_get_uint(value) > max) return {};
			return unsigned(yyjson_get_uint(value));
		}

		std::optional<Loadout> member(Builds::Group const& group, std::string const& id)
		{
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(group.document.data(), group.document.size(), 0), yyjson_doc_free);
			if (!doc) return {};
			auto list = yyjson_arr_iter_with(get(yyjson_doc_get_root(doc.get()), "members"));
			Value selected = nullptr;
			while (auto* row = yyjson_arr_iter_next(&list))
			{
				if (text(get(row, "id")) != id) continue;
				if (selected) return {};
				selected = row;
			}
			auto kind = text(get(selected, "kind"));
			if (kind != "player_config" && kind != "source_revision") return {};
			bool player = kind == "player_config";
			auto* saved = get(selected, "snapshot");
			auto* content = get(saved, "content");
			auto* config = get(saved, "config");
			Loadout result;
			result.definition = text(get(saved, "definition_id"));
			if (result.definition.empty() && !player) result.definition = text(get(content, "item"));
			if (result.definition.empty() || result.definition != group.definition) return {};
			result.rank = player ? number(saved, "rank", 256) : number(content, "item_rank", 256);
			if (player && !result.rank && yyjson_get_uint(get(saved, "xp")) >= 900000) result.rank = 30;
			result.evolutions = text(get(saved, "skill_tree"));
			if (result.evolutions.empty() && (yyjson_get_uint(get(saved, "feature_flags")) & 512))
				result.evolutions = "?";
			auto shards = yyjson_arr_iter_with(get(saved, "shard_slots"));
			while (auto* row = yyjson_arr_iter_next(&shards))
			{
				if (result.shards.size() >= 5) return {};
				auto id = text(get(row, "slot_id"));
				if (id.empty()) id = "shard-" + std::to_string(result.shards.size() + 1);
				result.shard_slots.push_back(std::move(id));
				result.shards.push_back(yyjson_is_str(row) ? text(row) : text(get(get(row, "upgrade"), "UpgradeType")));
			}
			if (!read_abilities(result, saved)) return {};
			auto* mods = player ? get(config, "upgrade_slots") : get(get(saved, "presentation"), "upgrades");
			if (!yyjson_is_arr(mods) || yyjson_arr_size(mods) > 32) return {};
			auto slots = yyjson_arr_iter_with(mods);
			while (auto* mod = yyjson_arr_iter_next(&slots))
			{
				auto pos = number(mod, player ? "slot" : "source_slot", 32);
				if (!pos || (!player && !*pos)) return {};
				auto key = text(get(mod, player ? "item_type" : "canonical_id"));
				auto slot = text(get(mod, "topology_slot"));
				if (!slot.empty()) result.upgrade_slots.emplace(*pos - unsigned(!player), std::move(slot));
				result.upgrades.emplace_back(
					*pos - unsigned(!player), std::move(key), number(mod, "rank", 128), std::string{});
			}
			return result;
		}

		Role expected(Profile const& value)
		{
			if (value.family == Family::frame) return Role::frame;
			return value.family == Family::pistol ? Role::secondary : Role::primary;
		}

		bool valid(Loadout& data, Role role)
		{
			if (auto* p = profile(data.definition); p && expected(*p) != role) return false;
			if (role != Role::frame && (!data.shards.empty() || !data.abilities.empty() || !data.ability_ranks.empty()))
				return false;
			if (role == Role::frame && data.rank && *data.rank > 30) return false;
			std::set<unsigned> slots;
			for (auto& mod : data.upgrades)
				if (mod.slot >= 32 || !slots.insert(mod.slot).second) return false;
			// Inventory regular positions ascend from the last visible slot. Element pairing follows visual order.
			std::ranges::sort(data.upgrades, {}, [](auto& mod) { return mod.slot < 8 ? 7 - mod.slot : mod.slot; });
			return true;
		}
	} // namespace

	namespace
	{
		bool named(std::string_view name, std::string_view selector)
		{
			return std::ranges::equal(
				name, selector, [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
		}

		using Match = std::pair<std::string, Role>;
		std::expected<Match, std::string> catalog_item(
			std::string const& selector, Role role, Pin const& suits, Pin const& weapons)
		{
			std::optional<Match> found;
			for (auto* source : {suits.get(), weapons.get()})
			{
				if (!source) continue;
				for (auto& [path, label] : source->labels)
				{
					if (role != Role::automatic && role != label.role) continue;
					if (selector != path && !named(label.name, selector)) continue;
					if (found) return std::unexpected("ambiguous catalog item: " + selector);
					found.emplace(path, label.role);
				}
			}
			if (!found) return std::unexpected("catalog item not found: " + selector);
			return std::move(*found);
		}

		std::expected<GearInstance const*, std::string> owned_item(Stock::Instances const& inventory,
			std::string const& selector, Role role, Pin const& suits, Pin const& weapons)
		{
			auto exact = inventory.rows.find(selector);
			if (exact != inventory.rows.end()) return &exact->second;
			GearInstance const* found = nullptr;
			std::string ambiguous;
			for (auto& [id, gear] : inventory.rows)
			{
				auto kind = category(gear.collection);
				if (role != Role::automatic && role != kind) continue;
				if (selector != gear.item)
				{
					auto& index = kind == Role::frame ? suits : weapons;
					if (!index) continue;
					auto label = index->labels.find(gear.item);
					if (label == index->labels.end() || !named(label->second.name, selector)) continue;
				}
				if (!found) found = &gear;
				else
				{
					if (ambiguous.empty()) ambiguous = "ambiguous equipment; select an instance: " + found->id;
					if (ambiguous.size() < 4000) ambiguous += ", " + id;
				}
			}
			if (!ambiguous.empty()) return std::unexpected(std::move(ambiguous));
			if (!found) return std::unexpected("equipment not found: " + selector);
			return found;
		}

		std::string default_slot(Role role, bool target)
		{
			if (role == Role::frame) return "warframe";
			if (role == Role::melee) return "melee";
			if (target) return "weapon";
			return role == Role::primary ? "primary" : "secondary";
		}
	} // namespace

	Inputs resolve(
		ReadStats const& op, Inventory const& stock, Answer const& saved, Pin const& suits, Pin const& weapons)
	{
		if (!saved) return std::unexpected(saved.error());
		auto const& groups = std::get<Builds>(*saved).groups;
		auto* inventory = stock ? stock->instances.get() : nullptr;
		std::optional<ActiveConfigs> active;
		std::set<std::string> instances, slots;
		RequestData data{};
		data.armor = op.armor;
		data.bounds = op.bounds;
		for (auto& e : op.effects) data.effects.emplace(e.key, e.count);
		unsigned index = 0;
		for (auto& choice : op.selections)
		{
			bool target = data.gear.empty();
			auto role = choice.role;
			BuildStats::Binding binding{};
			Loadout loadout;
			GearInstance const* gear = nullptr;
			if (auto* item = std::get_if<ReadStats::Item>(&choice.source))
			{
				if (item->unmodded)
				{
					auto match = catalog_item(item->selector, role, suits, weapons);
					if (!match) return std::unexpected(std::move(match.error()));
					loadout.definition = std::move(match->first);
					role = match->second;
					if (role == Role::frame) loadout.rank = 30;
					binding.unmodded = true;
				}
				else
				{
					if (!inventory) return std::unexpected(std::string("no observed equipment inventory"));
					auto match = owned_item(*inventory, item->selector, role, suits, weapons);
					if (!match) return std::unexpected(std::move(match.error()));
					gear = *match;
					binding.config = item->config;
					if (!binding.config)
					{
						if (!active) active = active_configs(*stock);
						if (!active) return std::unexpected(Fault::invalid);
						auto configs = active->find(gear->id);
						if (configs == active->end() || configs->second.size() != 1)
							return std::unexpected(
								"explicit config required for " + gear->id + ": no unique active config");
						binding.config = *configs->second.begin();
					}
				}
			}
			else if (auto* ref = std::get_if<ReadGear>(&choice.source))
			{
				if (!inventory || inventory->cursor != ref->expected) return std::unexpected(Fault::conflict);
				auto it = inventory->rows.find(ref->instance);
				if (it == inventory->rows.end()) return std::unexpected(Fault::invalid);
				gear = &it->second;
				binding.config = ref->snapshot;
			}
			else if (auto* ref = std::get_if<ReadStats::Member>(&choice.source))
			{
				if (index >= groups.size()) return std::unexpected(Fault::conflict);
				auto item = member(groups[index++], ref->id);
				if (!item) return std::unexpected(Fault::invalid);
				loadout = std::move(*item);
				data.result.groups.push_back(ref->group);
			}
			else loadout = std::get<Loadout>(choice.source);
			if (gear)
			{
				if (!instances.insert(gear->id).second)
					return std::unexpected("duplicate equipment instance: " + gear->id);
				role = category(gear->collection);
				if (role == Role::automatic || (choice.role != Role::automatic && choice.role != role))
					return std::unexpected(Fault::invalid);
				auto cfg = std::ranges::find(gear->configs, *binding.config, &GearInstance::Config::index);
				if (cfg == gear->configs.end())
					return std::unexpected("config " + std::to_string(*binding.config) + " not found on " + gear->id);
				binding.instance = gear->id;
				loadout.definition = gear->item;
				if (gear->xp >= 900000) loadout.rank = 30;
				loadout.upgrades = cfg->upgrades;
				loadout.shards = gear->shards;
				loadout.abilities = cfg->abilities;
				loadout.replaced_slot = cfg->replaced_slot;
				loadout.evolutions = gear->evolutions;
				if (loadout.evolutions.empty() && (gear->features & 512)) loadout.evolutions = "?";
				data.result.equipment = inventory->cursor;
			}
			if (!valid(loadout, role)) return std::unexpected(Fault::invalid);
			if (target)
			{
				if (role == Role::melee || (role == Role::frame && op.armor)) return std::unexpected(Fault::invalid);
				data.target = role;
				data.result.target = loadout.definition;
			}
			binding.definition = loadout.definition;
			binding.slot = choice.slot.empty() ? default_slot(role, target) : choice.slot;
			if (!slots.insert(binding.slot).second) return std::unexpected("duplicate slot: " + binding.slot);
			if (!data.slots.emplace(role, binding.slot).second)
			{
				if (role == Role::frame) return std::unexpected(std::string("multiple Warframes in buildset"));
				if (choice.slot.empty()) return std::unexpected(Fault::invalid);
				data.result.excluded.push_back("Additional context equipment effects excluded: " + binding.slot);
			}
			data.result.bindings.push_back(std::move(binding));
			data.gear.try_emplace(role, std::move(loadout));
		}
		return data;
	}
} // namespace retinue::service::stats
