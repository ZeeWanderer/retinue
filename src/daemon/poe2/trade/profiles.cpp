module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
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
		using Weights = std::map<std::string_view, int>;
		Weights const& weights(std::string_view category)
		{
			static const Weights amulet{{"Gem", 3}, {"Damage", 3}, {"Critical", 2}, {"Resistance", 2}, {"Defences", 2},
				{"Attribute", 1}, {"Mana", -1}};
			static const Weights ring{{"Resistance", 3}, {"Life", 3}, {"Attribute", 2}, {"Critical", 2}, {"Damage", 2},
				{"Speed", 1}, {"Mana", -1}, {"Minion", -2}};
			static const Weights boots{{"Speed", 3}, {"Resistance", 2}, {"Life", 2}, {"Defences", 2}, {"Attribute", 1},
				{"Mana", -1}, {"Minion", -2}, {"Caster", -2}};
			static const Weights gloves{{"Damage", 3}, {"Attack", 3}, {"Elemental", 2}, {"Critical", 2}, {"Speed", 2},
				{"Life", 1}, {"Resistance", 1}, {"Defences", 1}, {"Mana", -1}, {"Minion", -2}};
			static const Weights quiver{{"Damage", 3}, {"Critical", 3}, {"Attack", 2}, {"Elemental", 2}, {"Speed", 2},
				{"Life", 2}, {"Resistance", 1}, {"Mana", -1}, {"Minion", -2}};
			static const Weights jewel{{"Damage", 3}, {"Critical", 3}, {"Resistance", 2}, {"Life", 2}, {"Attribute", 2},
				{"Attack", 1}, {"Speed", 1}, {"Mana", -1}, {"Minion", -1}};
			static const Weights sceptre{{"Minion", 3}, {"Aura", 3}, {"Damage", 2}, {"Resistance", 2}, {"Attribute", 1},
				{"Mana", -1}, {"Attack", -2}};
			static const Weights shield{{"Defences", 3}, {"Resistance", 3}, {"Life", 2}, {"Attribute", 2}, {"Mana", 1},
				{"Critical", -1}, {"Attack", -1}, {"Minion", -2}};
			static const Weights caster{{"Caster", 3}, {"Critical", 3}, {"Elemental", 2}, {"Life", 1}, {"Defences", 1},
				{"Mana", -1}, {"Attack", -2}, {"Minion", -2}};
			static const Weights weapon{{"Damage", 3}, {"Critical", 3}, {"Attack", 2}, {"Elemental", 2},
				{"Physical", 2}, {"Caster", 2}, {"Speed", 2}, {"Life", 1}, {"Mana", -1}, {"Defences", -1},
				{"Minion", -2}};
			static const Weights defence{{"Resistance", 3}, {"Attribute", 2}, {"Life", 2}, {"Defences", 2},
				{"Mana", -1}, {"Critical", -1}, {"Minion", -2}};
			static const Weights none;
			if (category == "accessory.amulet") return amulet;
			if (category == "accessory.ring") return ring;
			if (category == "armour.boots") return boots;
			if (category == "armour.gloves") return gloves;
			if (category == "armour.quiver") return quiver;
			if (category.starts_with("jewel")) return jewel;
			if (category == "weapon.sceptre") return sceptre;
			if (category == "armour.shield" || category == "armour.buckler") return shield;
			if (category == "armour.focus" || category == "weapon.dagger" || category == "weapon.rod" ||
				category == "weapon.staff" || category == "weapon.wand" || category == "weapon.warstaff")
				return caster;
			if (category.starts_with("weapon.")) return weapon;
			if (category == "accessory.belt" || category == "armour.chest" || category == "armour.helmet" ||
				category == "flask")
				return defence;
			return none;
		}
		bool inverse(std::string const& id, double value)
		{
			static const std::set<std::string_view> always{"explicit.stat_2448633171", "explicit.stat_1692879867",
				"explicit.stat_388617051", "sanctum.stat_3096446459", "enchant.stat_3639275092",
				"explicit.stat_3639275092", "explicit.stat_2590797182", "implicit.stat_2590797182",
				"rune.stat_2590797182", "explicit.stat_2267564181", "sanctum.stat_3554921410",
				"explicit.stat_2282052746", "explicit.stat_1345835998", "explicit.stat_1228222525",
				"explicit.stat_2905515354", "rune.stat_2905515354", "explicit.stat_3694078435",
				"explicit.stat_1224838456"};
			static const std::set<std::string_view> negative{"explicit.stat_1389754388", "implicit.stat_1389754388",
				"explicit.stat_1181501418", "implicit.stat_1181501418", "enchant.stat_3917489142",
				"implicit.stat_3917489142", "explicit.stat_3917489142", "pseudo.pseudo_increased_item_found_rarity",
				"enchant.stat_924253255", "implicit.stat_924253255", "explicit.stat_924253255",
				"explicit.stat_2580617872", "explicit.stat_3441651621"};
			return always.contains(id) || (value < 0 && negative.contains(id)) ||
			       (value > 0 && id == "explicit.stat_2146799605");
		}

		Bounds limits(Modifier const& row, int lower, int upper)
		{
			if (!row.value) return {};
			auto n = *row.value;
			if (row.id == "property.lvl") return {{}, n};
			if (row.id == "property.str" || row.id == "property.dex" || row.id == "property.int") return {n, {}};
			if (row.id == "property.gem_sockets") return {n, n};
			if (row.id == "property.quality" || row.id == "property.stock") return {n, {}};
			bool property = row.section == "property";
			if (!property && !n) return {};
			if (!property && inverse(row.id, n))
			{
				auto tmp = lower;
				lower = -upper;
				upper = -tmp;
			}
			auto scale = std::floor(n) == n ? 1.0 : 100.0;
			bool fixed = !row.rolls.empty() && std::ranges::all_of(row.rolls, [](auto r) { return r.min == r.max; });
			auto bound = [&](int percent, bool min) -> std::optional<double>
			{
				if (std::abs(percent) == 50) return {};
				if (!percent || fixed) return n;
				auto value = n * scale + std::abs(n) * scale * percent / 100;
				if (property) return (min ? std::floor(value) : std::ceil(value)) / scale;
				return std::floor(value + 0.5) / scale;
			};
			return {bound(lower, true), bound(upper, false)};
		}

		bool required_filter(Modifier const& row, std::string const& category)
		{
			static const std::set<std::string_view> required{"implicit.stat_1980802737", "implicit.stat_1028592286",
				"implicit.stat_2321178454", "implicit.stat_3885405204", "implicit.stat_1541903247",
				"implicit.stat_1967051901", "implicit.stat_1978899297", "implicit.stat_3981240776",
				"implicit.stat_2250533757", "pseudo.pseudo_number_of_unrevealed_mods"};
			return row.selected || required.contains(row.id) ||
			       (row.section == "implicit" && category.starts_with("map")) ||
			       (row.id == "pseudo.pseudo_number_of_affix_mods" && category == "map.waystone") ||
			       (row.affix == "Suffix" && category == "map.tablet") ||
			       (row.section == "skill" && (category == "accessory.amulet" || row.value.value_or(0) >= 19));
		}

		bool custom(Modifier const& row, Recipe const& recipe)
		{
			auto includes = [&](std::string_view s)
			{
				return std::ranges::find(recipe.sections, s) != recipe.sections.end();
			};
			if (row.section == "property")
				return row.selected && (includes("explicit") || includes("fractured") || includes("desecrated"));
			return includes(row.section) && (row.section != "pseudo" || row.selected);
		}

		double score(std::vector<Modifier*> const& group, Weights const& rules)
		{
			static const std::map<std::string_view, double> bonuses{{"melee_skill_gem_level_+", 3},
				{"projectile_skill_gem_level_+", 3}, {"trap_skill_gem_level_+", 3}, {"local_spirit", 3},
				{"local_spirit_+%", 2}, {"local_jewel_display_radius_change", 2}, {"base_item_found_rarity_+%", 2},
				{"local_energy_shield", 0.5}, {"local_energy_shield_+%", 0.5},
				{"base_life_regeneration_rate_per_minute", -2}};
			auto& first = *group.front();
			double value = 1;
			if (first.best_tier && first.tier >= first.best_tier && first.tiers >= first.tier)
				value = 2.0 * (first.tiers - first.tier + 1) / (first.tiers - first.best_tier + 1);
			std::vector<int> weights;
			for (auto& tag : first.tags)
			{
				auto match = rules.find(tag);
				weights.push_back(match == rules.end() ? 0 : match->second);
			}
			std::ranges::sort(weights, std::greater{});
			if (weights.size() == 1 && weights.front() >= 2) value += 0.5;
			for (unsigned i = 0; i < std::min<std::size_t>(3, weights.size()); ++i)
				value += weights[i] * (0.75 - 0.25 * i);
			Roll rolls{};
			bool any = false;
			for (auto* row : group)
			{
				if (!row->sources.empty())
				{
					auto it = bonuses.find(row->sources.front());
					if (it != bonuses.end()) value += it->second;
				}
				for (auto& r : row->rolls)
				{
					any = true;
					rolls.value += r.value;
					rolls.min += r.min;
					rolls.max += r.max;
				}
			}
			if (any) value += rolls.min == rolls.max ? 0.25 : 0.5 * (rolls.value - rolls.min) / (rolls.max - rolls.min);
			return value;
		}

		bool base_candidate(Item const& item)
		{
			if (item.rarity == "Normal" || std::ranges::contains(item.conditions, "Fractured Item")) return true;
			auto limit = maximum_quality(item);
			for (auto& row : item.modifiers)
			{
				if (row.section == "fractured") return true;
				if (row.id == "property.quality" && row.value.value_or(0) > limit) return true;
			}
			auto& c = item.category;
			static const std::set<std::string_view> two{"weapon.bow", "weapon.staff", "weapon.warstaff",
				"weapon.twoaxe", "weapon.twomace", "weapon.twosword", "weapon.talisman", "weapon.rod",
				"weapon.crossbow", "armour.chest"};
			int maximum = two.contains(c)                                                                ? 2 :
			              (c.starts_with("armour.") || c.starts_with("weapon.")) && c != "armour.quiver" ? 1 :
			                                                                                               0;
			if (item.name == "Darkness Enthroned" || item.name == "Mahuxotl's Machination") maximum = 2;
			if (item.name == "Morior Invictus") maximum = 4;
			for (auto& prop : item.properties)
			{
				auto& line = prop.text;
				if (line.starts_with("Sockets: ") && line.find_first_not_of(" S-", 9) == line.npos &&
					std::ranges::count(std::string_view(line).substr(9), 'S') > maximum)
					return true;
			}
			return false;
		}

		bool corrupted(Item const& item)
		{
			return std::ranges::contains(item.conditions, "Corrupted") ||
			       std::ranges::contains(item.conditions, "Twice Corrupted");
		}

		bool jewel(std::string_view type)
		{
			return type == "jewel" || type == "jewel.base" || type == "jewel.abyss";
		}

		void classify(Item& item)
		{
			auto& type = item.category;
			bool fixed = locked(item), unknown = std::ranges::contains(item.conditions, "Unidentified");
			bool unique = item.rarity == "Unique";
			bool map = type.starts_with("map");
			bool flask =
				type.starts_with("flask") || type.starts_with("sanctum.relic") || item.base == "Prospero's Coin";
			item.offer_exact = (type == "map.tablet" || jewel(type)) ?
			                       item.rarity == "Magic" || item.rarity == "Rare" :
			                       item.rarity == "Rare" && (type.starts_with("weapon") || type.starts_with("armour") ||
																type.starts_with("accessory"));
			item.base_required =
				map || flask || unique || item.rarity == "Gem" || item.rarity == "Currency" || item.rarity == "Quest";
			if (!fixed && base_candidate(item)) item.profile = "base";
			else if (flask) item.profile = "relic-flask";
			else if (unique) item.profile = "unique";
			else if (fixed && type != "map.waystone" && !(item.offer_exact && corrupted(item)))
				item.profile = "unmodifiable";
			else item.profile = "nonunique";
			auto equipment = type.empty() || type.starts_with("weapon") || type.starts_with("armour") ||
			                 type.starts_with("accessory") || type.starts_with("jewel") || map;
			item.automatic =
				item.unavailable.empty() && !(unique && unknown) &&
				(!equipment || unique || item.rarity == "Gem" || item.rarity == "Currency" || item.profile == "base");
		}

		// Scores belong to affixes, but a search spends its budget on distinct filters.
		// Keep the full order: players can select a lower-ranked line before switching to Broad.
		struct Rank
		{
			double score;
			bool suffix;
			unsigned position{};
		};
		using RankingById = std::map<std::string_view, Rank>;

		RankingById ordered_filters(Item const& item, bool special)
		{
			RankingById filters;
			std::vector<Rank*> order;
			auto add = [&](Modifier const& row)
			{
				if (row.resolution != "resolved" || row.id.empty() || !row.merged_into.empty()) return;
				if (special && row.section != "explicit" && row.section != "pseudo") return;
				if (!row.score && !(special && item.category == "map.tablet" && row.section == "explicit")) return;
				auto value = row.score.value_or(0);
				auto [it, inserted] = filters.try_emplace(row.id, Rank{value, false});
				auto& rank = it->second;
				if (inserted) order.push_back(&rank);
				rank.score = std::max(value, rank.score);
				if (special && row.affix == "Suffix") rank.suffix = true;
			};
			for (auto& row : item.modifiers)
				if (row.section == "property") add(row);
			for (auto& row : item.modifiers)
				if (row.section != "property") add(row);
			std::ranges::stable_sort(order,
				[](auto* a, auto* b)
				{
					if (a->score != b->score) return a->score > b->score;
					return a->suffix && !b->suffix;
				});
			unsigned position = 0;
			for (auto* rank : order) rank->position = ++position;
			return filters;
		}
	} // namespace

	bool locked(Item const& item)
	{
		return std::ranges::any_of(item.conditions,
			[](auto& flag)
			{
				return flag == "Corrupted" || flag == "Twice Corrupted" || flag == "Mirrored" || flag == "Sanctified" ||
				       flag == "Unmodifiable";
			});
	}

	void profiles(Item& item, Book const& book, std::span<Recipe const> recipes)
	{
		classify(item);
		derive(item, book[Section::stats]);
		// A shared stat suffix is not sufficient: both filters must describe the
		// same rolls and the ordinary filter cannot already belong to another line.
		auto& stats = book[Section::stats];
		for (auto& row : item.modifiers)
		{
			if (row.resolution != "resolved" ||
				(row.section != "desecrated" && row.section != "fractured" && row.section != "crafted") ||
				!row.id.starts_with(row.section + ".") || row.id.contains(','))
				continue;
			auto suffix = row.id.substr(row.section.size());
			auto alias = "explicit" + suffix;
			auto exact = stats.by_id.find(row.id);
			auto ordinary = stats.by_id.find(alias);
			if (exact == stats.by_id.end() || ordinary == stats.by_id.end()) continue;
			auto& a = stats.entries[exact->second];
			auto& b = stats.entries[ordinary->second];
			if (a.label != b.label || a.numeric != b.numeric || !a.options.empty() || !b.options.empty()) continue;
			if (std::ranges::any_of(item.modifiers,
					[&](auto& other)
					{
						return &row != &other && other.id.ends_with(suffix) &&
						       (other.section == "explicit" || other.section == "desecrated" ||
								   other.section == "fractured" || other.section == "crafted");
					}))
				continue;
			row.explicit_id = std::move(alias);
		}
		std::map<unsigned, std::vector<Modifier*>> groups;
		std::map<std::string, Modifier*> derived;
		for (auto& row : item.modifiers)
		{
			if (row.section == "pseudo" || row.section == "property") derived.emplace(row.id, &row);
			else groups[row.group].push_back(&row);
		}
		// A rank belongs to the whole affix. Only the lines consumed by a
		// derived criterion transfer their rank; hybrid siblings stay eligible.
		if (item.rarity != "Unique" && !item.category.starts_with("map"))
		{
			for (auto& [_, rows] : groups)
			{
				if (std::ranges::any_of(rows,
						[](auto& row)
						{
							return row->resolution != "resolved" ||
							       (row->section != "explicit" && row->section != "desecrated" &&
									   row->section != "crafted");
						}))
					continue;
				auto value = score(rows, weights(item.category));
				for (auto* row : rows)
				{
					row->score = value;
					for (auto& name : row->merged_into)
					{
						auto it = derived.find(name);
						if (it == derived.end()) continue;
						auto& previous = it->second->score;
						previous = std::max(value, previous.value_or(value));
					}
				}
			}
		}
		bool tablet = item.offer_exact && item.category == "map.tablet";
		bool is_jewel = item.offer_exact && jewel(item.category);
		bool special = tablet || is_jewel;
		bool is_corrupted = corrupted(item);
		unsigned limit = 4;
		if (tablet) limit = 2;
		else if (is_jewel) limit = book.base_has_tag(item.base, "radius_jewel") ? 2 : 3;
		else if (item.offer_exact && is_corrupted) limit = 3;
		auto ranks = ordered_filters(item, special);
		for (auto& row : item.modifiers)
		{
			if (row.resolution != "resolved") continue;
			row.fuzzy = limits(row, -10, 50);
			row.all_mods = limits(row, 0, 50);
			bool required = required_filter(row, item.category);
			auto it = ranks.find(row.id);
			auto* rank = it == ranks.end() ? nullptr : &it->second;
			bool ordinary = rank && rank->score >= 3 && rank->position <= 4;
			row.selected = required || ordinary;
			for (auto& recipe : recipes)
				row.presets.push_back(
					{recipe.id, required || custom(row, recipe), limits(row, recipe.lower, recipe.upper)});
			row.baseline =
				required || row.section == "implicit" || row.section == "fractured" || row.section == "skill";
			row.exact = required || (row.section == "property" ? row.selected : row.merged_into.empty());
			if (item.offer_exact)
			{
				if (rank) row.broad_rank = rank->position;
				bool ranked = rank && rank->position <= limit && (special || rank->score >= 3);
				bool implicit = row.section == "implicit" && (tablet || (is_jewel && is_corrupted));
				row.selected = ranked || implicit || (row.section == "property" && required);
			}
		}
	}
} // namespace retinue::service::trade
