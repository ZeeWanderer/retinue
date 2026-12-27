module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.poe2.trade.service;
import retinue.operations;

namespace retinue::service::trade
{
	namespace
	{
		using Keys = std::vector<std::string>;
		void properties_consumed(Item& item)
		{
			if (item.rarity == "Unique") return;
			static const std::map<Keys, Keys> targets{{{"local_attack_speed_+%"}, {"property.aps"}},
				{{"local_critical_strike_chance"}, {"property.crit"}},
				{{"local_minimum_added_physical_damage", "local_maximum_added_physical_damage"}, {"property.pdps"}},
				{{"local_physical_damage_+%", "local_weapon_no_physical_damage"}, {"property.pdps"}},
				{{"local_minimum_added_fire_damage", "local_maximum_added_fire_damage"}, {"property.edps"}},
				{{"local_minimum_added_cold_damage", "local_maximum_added_cold_damage"}, {"property.edps"}},
				{{"local_minimum_added_lightning_damage", "local_maximum_added_lightning_damage"}, {"property.edps"}},
				{{"local_base_physical_damage_reduction_rating"}, {"property.ar"}},
				{{"local_physical_damage_reduction_rating_+%"}, {"property.ar"}},
				{{"local_base_evasion_rating"}, {"property.ev"}}, {{"local_evasion_rating_+%"}, {"property.ev"}},
				{{"local_energy_shield"}, {"property.es"}}, {{"local_energy_shield_+%"}, {"property.es"}},
				{{"local_armour_and_evasion_+%"}, {"property.ar", "property.ev"}},
				{{"local_armour_and_energy_shield_+%"}, {"property.ar", "property.es"}},
				{{"local_evasion_and_energy_shield_+%"}, {"property.ev", "property.es"}},
				{{"local_armour_and_evasion_and_energy_shield_+%"}, {"property.ar", "property.ev", "property.es"}},
				{{"base_maximum_ward"}, {"property.ward"}}, {{"local_ward_+%"}, {"property.ward"}},
				{{"local_spirit"}, {"property.spirit"}}, {{"local_spirit_+%"}, {"property.spirit"}}};
			std::set<std::string> properties;
			std::set<unsigned> blocked;
			for (auto& row : item.modifiers)
			{
				if (row.section == "property") properties.emplace(row.id);
				if (row.section == "fractured" || row.resolution != "resolved") blocked.emplace(row.group);
			}
			for (auto& row : item.modifiers)
			{
				if (row.sources.empty() || blocked.contains(row.group)) continue;
				auto it = targets.find(row.sources);
				if (it != targets.end())
					for (auto& target : it->second)
						if (properties.contains(target)) row.merged_into.push_back(target);
			}
		}

		struct Input
		{
			Roll roll;
			std::set<unsigned> sources;
		};
		struct Term
		{
			std::string name;
			unsigned scale{1}, required{1};
		};
		struct Derived
		{
			Item& item;
			Index const& stats;
			std::map<std::string, std::vector<Input>> inputs;

			void criterion(std::string const& name, Input const& total, bool combine)
			{
				auto found = stats.by_id.find("pseudo.pseudo_" + name);
				if (found == stats.by_id.end()) return;
				auto& template_row = stats.entries[found->second];
				if (!template_row.numeric || std::ranges::count(template_row.label, '#') != 1) return;
				auto& row = item.modifiers.emplace_back();
				row.text = template_row.label;
				row.id = template_row.id;
				row.resolution = "resolved";
				row.section = "pseudo";
				row.value = total.roll.value;
				row.rolls.push_back(total.roll);
				if (*row.value < 0 && row.text.starts_with("+#")) row.text.erase(0, 1);
				row.text.replace(row.text.find('#'), 1, std::format("{}", *row.value));
				if (*row.value == 1)
					if (auto pos = row.text.find("Modifiers"); pos != row.text.npos) row.text.erase(pos + 8, 1);
				if (combine)
					for (auto id : total.sources) item.modifiers[id].merged_into.push_back(row.id);
			}

			void sum(std::string const& name, std::initializer_list<Term> terms, bool visible = true)
			{
				Input total{};
				unsigned required = 1, used{};
				for (auto& t : terms)
				{
					auto found = inputs.find(t.name);
					if (found == inputs.end()) continue;
					for (auto& v : found->second)
					{
						total.roll.value += v.roll.value * t.scale;
						total.roll.min += v.roll.min * t.scale;
						total.roll.max += v.roll.max * t.scale;
						total.sources.insert(v.sources.begin(), v.sources.end());
						required = std::max(required, t.required);
						++used;
					}
				}
				if (!used || std::abs(total.roll.value) > 1e9 || std::abs(total.roll.min) > 1e9 ||
					std::abs(total.roll.max) > 1e9)
					return;
				inputs[name].push_back(total);
				if (visible && used >= required) criterion(name, total, true);
			}

			void aggregates()
			{
				for (unsigned i = 0; i < item.modifiers.size(); ++i)
				{
					auto& r = item.modifiers[i];
					if (r.resolution != "resolved" || r.section == "fractured" || r.sources.size() != 1 ||
						r.rolls.size() != 1)
						continue;
					inputs[r.sources.front()].push_back({r.rolls.front(), {i}});
				}
				Term all{"additional_all_attributes", 1, 2};
				sum("total_strength",
					{{"additional_strength"}, {"additional_strength_and_dexterity"},
						{"additional_strength_and_intelligence"}, all},
					false);
				sum("total_dexterity",
					{{"additional_dexterity"}, {"additional_strength_and_dexterity"},
						{"additional_dexterity_and_intelligence"}, all},
					false);
				sum("total_intelligence",
					{{"additional_intelligence"}, {"additional_dexterity_and_intelligence"},
						{"additional_strength_and_intelligence"}, all},
					false);
				sum("total_attributes", {{"total_strength"}, {"total_dexterity"}, {"total_intelligence"}});
				sum("total_life", {{"base_maximum_life"}, {"total_strength", 2, 2}});
				sum("total_mana", {{"base_maximum_mana"}, {"total_intelligence", 2, 2}});
				for (std::string element : {"fire", "cold", "lightning"})
					sum("total_" + element + "_resistance",
						{{"base_" + element + "_damage_resistance_%"}, {"base_resist_all_elements_%", 1, 2},
							{element + "_and_chaos_damage_resistance_%"}},
						false);
				sum("total_elemental_resistance",
					{{"total_fire_resistance"}, {"total_cold_resistance"}, {"total_lightning_resistance"}});
				sum("total_chaos_resistance",
					{{"base_chaos_damage_resistance_%"}, {"fire_and_chaos_damage_resistance_%"},
						{"cold_and_chaos_damage_resistance_%"}, {"lightning_and_chaos_damage_resistance_%"}});
				if (item.rarity != "Unique") sum("increased_movement_speed", {{"base_movement_velocity_+%"}});
			}

			void counts()
			{
				if (item.rarity != "Rare" && item.rarity != "Magic") return;
				int limit = item.rarity == "Magic"                                              ? 1 :
				            item.category == "map.tablet" || item.category.starts_with("jewel") ? 2 :
				                                                                                  3;
				int prefix = limit, suffix = limit;
				bool known = true;
				std::set<unsigned> prefixes, suffixes, crafted;
				std::set<unsigned> hidden_prefix, hidden_suffix;
				for (unsigned i = 0; i < item.modifiers.size(); ++i)
				{
					auto& row = item.modifiers[i];
					if (row.section == "implicit" && row.sources.size() == 1 && row.value &&
						std::abs(*row.value) <= 6 && std::trunc(*row.value) == *row.value)
					{
						if (row.sources.front() == "local_maximum_prefixes_allowed_+") prefix += int(*row.value);
						if (row.sources.front() == "local_maximum_suffixes_allowed_+") suffix += int(*row.value);
					}
					if (row.section != "explicit" && row.section != "fractured" && row.section != "desecrated" &&
						row.section != "crafted")
						continue;
					if (row.resolution == "unrevealed")
					{
						if (row.affix == "Prefix") hidden_prefix.emplace(i);
						if (row.affix == "Suffix") hidden_suffix.emplace(i);
					}
					if (row.affix == "Prefix") prefixes.emplace(row.group);
					else if (row.affix == "Suffix") suffixes.emplace(row.group);
					else known = false;
					if (row.section == "crafted" || std::ranges::find(row.tags, "Crafted") != row.tags.end())
						crafted.emplace(row.group);
				}
				auto count = [&](std::string key, int value, int max, std::set<unsigned> ids = {})
				{
					if (value > 0)
						criterion("number_of_" + key + "_mods",
							{{double(value), 1, double(std::max(value, max))}, std::move(ids)}, true);
				};
				auto sides = item.modifiers.size();
				count("unrevealed_prefix", hidden_prefix.size(), 0, hidden_prefix);
				count("unrevealed_suffix", hidden_suffix.size(), 0, hidden_suffix);
				if (!hidden_prefix.empty() && !hidden_suffix.empty())
				{
					hidden_prefix.insert(hidden_suffix.begin(), hidden_suffix.end());
					auto total = hidden_prefix.size();
					// Only a valid combined filter can hide both independent choices.
					for (auto i = sides; i < item.modifiers.size(); ++i) hidden_prefix.insert(i);
					count("unrevealed", total, 0, std::move(hidden_prefix));
				}
				if (!known || (prefixes.empty() && suffixes.empty()) ||
					std::ranges::find(item.conditions, "Unidentified") != item.conditions.end())
					return;
				int p = prefixes.size(), s = suffixes.size();
				count("affix", p + s, prefix + suffix);
				count("crafted", crafted.size(), 0);
				if (locked(item)) return;
				count("empty_prefix", prefix - p, prefix);
				count("empty_suffix", suffix - s, suffix);
				if (prefix > p && suffix > s) count("empty_affix", prefix + suffix - p - s, prefix + suffix);
			}
		};
	} // namespace

	void derive(Item& item, Index const& stats)
	{
		properties_consumed(item);
		Derived derived{item, stats, {}};
		derived.aggregates();
		derived.counts();
	}
} // namespace retinue::service::trade
