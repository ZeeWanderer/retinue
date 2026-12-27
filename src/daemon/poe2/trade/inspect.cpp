module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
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
	std::string category(std::string_view name)
	{
		static const std::map<std::string_view, std::string_view> names{{"Amulet", "accessory.amulet"},
			{"Belt", "accessory.belt"}, {"Ring", "accessory.ring"}, {"Body Armour", "armour.chest"},
			{"Boots", "armour.boots"}, {"Gloves", "armour.gloves"}, {"Helmet", "armour.helmet"},
			{"Shield", "armour.shield"}, {"Buckler", "armour.buckler"}, {"Focus", "armour.focus"},
			{"Quiver", "armour.quiver"}, {"Jewel", "jewel"}, {"Abyss Jewel", "jewel.abyss"},
			{"AbyssJewel", "jewel.abyss"}, {"Bow", "weapon.bow"}, {"Claw", "weapon.claw"},
			{"Crossbow", "weapon.crossbow"}, {"Dagger", "weapon.dagger"}, {"Flail", "weapon.flail"},
			{"Spear", "weapon.spear"}, {"One Hand Axe", "weapon.oneaxe"}, {"One Hand Mace", "weapon.onemace"},
			{"One Hand Sword", "weapon.onesword"}, {"Two Hand Axe", "weapon.twoaxe"},
			{"Two Hand Mace", "weapon.twomace"}, {"Two Hand Sword", "weapon.twosword"}, {"Sceptre", "weapon.sceptre"},
			{"Wand", "weapon.wand"}, {"Staff", "weapon.staff"}, {"Warstaff", "weapon.warstaff"},
			{"Talisman", "weapon.talisman"}, {"FishingRod", "weapon.rod"}, {"LifeFlask", "flask.life"},
			{"ManaFlask", "flask.mana"}, {"Charm", "flask.charm"}, {"UtilityFlask", "flask"},
			{"Relic", "sanctum.relic"}, {"Map", "map.waystone"}, {"Waystone", "map.waystone"},
			{"TowerAugmentation", "map.tablet"}, {"Tablet", "map.tablet"}, {"Precursor Tablet", "map.tablet"},
			{"Active Skill Gem", "gem.activegem"}, {"Meta Skill Gem", "gem.metagem"},
			{"Support Skill Gem", "gem.supportgem"}, {"Body Armours", "armour.chest"}, {"Foci", "armour.focus"},
			{"Staves", "weapon.staff"}, {"Warstaves", "weapon.warstaff"}, {"Life Flasks", "flask.life"},
			{"Mana Flasks", "flask.mana"}, {"Skill Gems", "gem.activegem"}, {"Support Gems", "gem.supportgem"}};
		auto it = names.find(name);
		if (it == names.end() && name.ends_with('s')) it = names.find(name.substr(0, name.size() - 1));
		return it == names.end() ? std::string{} : std::string(it->second);
	}
	namespace
	{
		using Lines = std::span<std::string const>;
		unsigned integer(std::string_view s)
		{
			unsigned n{};
			auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), n);
			return error == std::errc{} && end == s.data() + s.size() ? n : 0;
		}
		bool one_of(std::string_view name, std::initializer_list<std::string_view> choices)
		{
			return std::ranges::find(choices, name) != choices.end();
		}
		bool flag(std::string_view line)
		{
			return one_of(line, {"Unidentified", "Corrupted", "Twice Corrupted", "Mirrored", "Split", "Unmodifiable",
									"Sanctified", "Fractured Item"});
		}
		bool property(std::string_view line)
		{
			auto colon = line.find(':');
			return colon != line.npos &&
			       one_of(line.substr(0, colon),
					   {"Quality", "Armour", "Evasion Rating", "Energy Shield", "Ward", "Runic Ward", "Physical Damage",
						   "Elemental Damage", "Chaos Damage", "Critical Hit Chance", "Critical Strike Chance",
						   "Attacks per Second", "Reload Time", "Sockets", "Requires", "Requirements", "Level", "Str",
						   "Dex", "Int", "Spirit", "Block chance", "Block Chance", "Stack Size", "Item Level",
						   "Gem Level", "Waystone Tier", "Revives Available", "Pack Size", "Waystone Drop Chance",
						   "Item Quantity", "Item Rarity"});
		}
		std::string_view suffix(std::string_view line)
		{
			auto open = line.rfind(" (");
			if (open == line.npos || !line.ends_with(')')) return {};
			auto id = line.substr(open + 2, line.size() - open - 3);
			if (one_of(id, {"implicit", "explicit", "rune", "augment", "crafted", "fractured", "enchant", "desecrated",
							   "mutated"}))
				return id;
			return {};
		}
		Modifier decorator(std::string_view line, unsigned group)
		{
			Modifier result;
			result.group = group;
			auto header = line.substr(0, line.find(" Modifier"));
			if (header.contains("Fractured")) result.section = "fractured";
			else if (header.contains("Crafted")) result.section = "crafted";
			else if (header.contains("Desecrated")) result.section = "desecrated";
			else if (header.contains("Enchant") || header.contains("Corrupted Implicit")) result.section = "enchant";
			else if (header.contains("Implicit")) result.section = "implicit";
			else if (header.contains("Augment") || header.contains("Rune")) result.section = "augment";
			else if (header.contains("Vaal Unique")) result.section = "mutated";
			else if (header.contains("Unique") || header.contains("Prefix") || header.contains("Suffix"))
				result.section = "explicit";
			else result.section = "unknown";
			if (header.contains("Prefix")) result.affix = "Prefix";
			if (header.contains("Suffix")) result.affix = "Suffix";
			if (auto quote = line.find('"'); quote != line.npos)
			{
				auto end = line.find('"', quote + 1);
				if (end != line.npos) result.name = line.substr(quote + 1, end - quote - 1);
			}
			auto tier = line.find("(Tier: ");
			if (tier == line.npos) tier = line.find("(Rank: ");
			if (tier != line.npos)
			{
				auto tail = line.substr(tier + 7);
				result.tier = integer(tail.substr(0, tail.find(')')));
				if (result.tier >= 1000) result.tier = 0;
			}
			if (auto marker = line.find("\xe2\x80\x94"); marker != line.npos)
			{
				auto tags = line.substr(marker + 3);
				tags = tags.substr(0, tags.find('}'));
				while (!tags.empty())
				{
					auto comma = tags.find(',');
					auto tag = clean(tags.substr(0, comma));
					if (!tag.empty()) result.tags.push_back(std::move(tag));
					if (comma == tags.npos) break;
					tags.remove_prefix(comma + 1);
				}
			}
			return result;
		}

		bool section(Item& item, Lines lines, unsigned& group, bool decorated, Book const& book, bool evaluate)
		{
			bool marked = std::ranges::any_of(lines, [](auto& s) { return s.starts_with('{') || !suffix(s).empty(); });
			bool waystone = item.item_class == "Waystones";
			Modifier context;
			context.section = "explicit";
			for (std::size_t i = 0; i < lines.size(); ++i)
			{
				std::string_view line = lines[i];
				if (line.starts_with('{'))
				{
					context = decorator(line, ++group);
					continue;
				}
				if (flag(line))
				{
					item.conditions.emplace_back(line);
					continue;
				}
				if (line.starts_with("Item Level: "))
				{
					item.level = integer(line.substr(12));
					if (!item.level || item.level > 100) return false;
					continue;
				}
				if (line.starts_with("Note:") || line.starts_with("Can be used in a Map Device")) continue;
				bool requirements = lines.front() == "Requirements:" || lines.front() == "Requires:";
				if (line == "Requirements:" || line == "Requires:") continue;
				if (requirements || line.starts_with("Requires: ") || line.starts_with("Requirements: "))
				{
					auto needs = requirements ? line : line.substr(line.find(':') + 2);
					while (!needs.empty() && item.requirements.size() < 16)
					{
						auto comma = needs.find(',');
						auto part = clean(needs.substr(0, comma));
						if (part.starts_with("Level ")) part.insert(5, ":");
						if (!part.empty()) item.requirements.emplace_back(std::move(part));
						if (comma == needs.npos) break;
						needs.remove_prefix(comma + 1);
					}
					continue;
				}
				if (property(line))
				{
					item.properties.emplace_back(std::string(line));
					continue;
				}
				if (item.rarity == "Currency" || item.rarity == "Quest" || item.rarity == "Gem") continue;
				auto id = suffix(line);
				if (!id.empty()) line.remove_suffix(id.size() + 3);
				constexpr std::string_view fixed = " \xe2\x80\x94 Unscalable Value";
				if (line.ends_with(fixed)) line.remove_suffix(fixed.size());
				// A veiled slot is a separate affix, even inside an advanced clipboard
				// block. Do not inherit the preceding tier, name, rolls or tags.
				if ((id.empty() || id == "desecrated") && (line == "Desecrated Prefix" || line == "Desecrated Suffix"))
				{
					auto& row = item.modifiers.emplace_back();
					row.text = line;
					row.resolution = "unrevealed";
					row.section = "desecrated";
					row.group = ++group;
					row.affix = line.substr(11);
					continue;
				}
				if (decorated && !marked && !waystone) continue;
				Modifier row = context;
				if (!row.group) row.group = ++group;
				if (!id.empty()) row.section = id == "rune" ? "augment" : id;
				row.text = line;
				row.resolution = "unknown";
				std::string combined(line);
				auto last = i;
				for (auto j = i; j < std::min(lines.size(), i + 8); ++j)
				{
					if (j != i)
					{
						auto& next = lines[j];
						if (next.starts_with('{') || property(next) || flag(next) || !suffix(next).empty()) break;
						combined += '\n';
						combined += next;
					}
					Modifier candidate = row;
					candidate.text = combined;
					candidate.id.clear();
					candidate.rolls.clear();
					candidate.value.reset();
					if (resolve(candidate, book[Section::stats]))
					{
						if (!evaluate) candidate.text = combined;
						row = std::move(candidate);
						last = j;
					}
					if (!suffix(lines[i]).empty()) break;
				}
				i = last;
				// Keep unmatched clipboard blocks local. Only a marked affix or a
				// catalog match establishes that a line is a provider-facing stat.
				if (!marked && row.resolution == "unknown") row.section = "unknown";
				if (marked || waystone || row.resolution != "unknown" || (!decorated && item.level))
					item.modifiers.push_back(std::move(row));
			}
			return true;
		}

		void identity(Item& item, Book const& book, bool evaluate)
		{
			auto base = item.base;
			auto& items = book[Section::items];
			if (item.rarity == "Magic")
			{
				for (auto& row : item.modifiers)
				{
					if (row.name.empty()) continue;
					if (row.affix == "Prefix" && base.starts_with(row.name + " ")) base.erase(0, row.name.size() + 1);
					if (row.affix == "Suffix" && base.ends_with(" " + row.name))
						base.resize(base.size() - row.name.size() - 1);
				}
				if (evaluate && !items.by_id.contains(base))
				{
					std::string best;
					bool ambiguous = false;
					auto full = " " + base + " ";
					for (auto& [key, _] : items.by_id)
					{
						if (key.size() < best.size() || !full.contains(" " + key + " ")) continue;
						ambiguous = best.size() == key.size();
						best = key;
					}
					if (!best.empty() && !ambiguous) base = std::move(best);
				}
			}
			item.wiki = "https://poe2wiki.net/index.php?search=" +
			            escape(item.rarity == "Unique" && !item.name.empty() ? item.name : base);
			item.category = category(item.item_class);
			enrich(item, book, base);
			if (!evaluate) return;
			item.base = base;
			if (item.rarity == "Currency")
			{
				auto& currencies = book[Section::currencies];
				auto it = currencies.matches.find(base);
				if (it != currencies.matches.end() && it->second.size() == 1)
					item.instrument = currencies.entries[it->second.front()].id;
				else item.unavailable = "unknown_currency";
			}
			else if (auto it = items.matches.find(base); it != items.matches.end())
			{
				if (item.rarity == "Unique" && item.name.empty())
				{
					if (std::ranges::contains(item.conditions, "Unidentified"))
					{
						for (auto id : it->second)
							if (auto& name = items.entries[id].label; !name.empty()) item.variants.push_back(name);
					}
					if (item.variants.empty()) item.unavailable = "unidentified_unique";
					else if (item.variants.size() == 1)
					{
						item.name = std::move(item.variants.front());
						item.variants.clear();
					}
				}
			}
			else if (item.rarity != "Gem") item.unavailable = "not_in_trade_catalog";
		}
	} // namespace

	std::optional<Item> inspect(
		std::string_view text, Book const& book, ItemPurpose purpose, std::span<Recipe const> recipes)
	{
		auto evaluate = purpose != ItemPurpose::inspect;
		std::vector<std::string> lines;
		while (!text.empty())
		{
			auto end = text.find('\n');
			auto line = clean(text.substr(0, end));
			if (lines.size() >= 512 || line.size() > 4096) return {};
			if (!line.empty()) lines.push_back(std::move(line));
			if (end == text.npos) break;
			text.remove_prefix(end + 1);
		}
		Item item;
		auto all = Lines(lines);
		if (!all.empty() && all.front().starts_with("Item Class: "))
		{
			item.item_class = all.front().substr(12);
			all = all.subspan(1);
		}
		if (all.empty() || !all.front().starts_with("Rarity: ")) return {};
		item.rarity = all.front().substr(8);
		if (!one_of(item.rarity, {"Normal", "Magic", "Rare", "Unique", "Gem", "Currency", "Quest"})) return {};
		all = all.subspan(1);
		auto names = std::ranges::find(all, "--------") - all.begin();
		if (names == 2 && (item.rarity == "Rare" || item.rarity == "Unique")) item.name = all.front();
		else if (names != 1) return {};
		item.base = all[names - 1];
		if (item.base.size() > 256 || item.name.size() > 256) return {};
		all = all.subspan(names);
		auto decorated = std::ranges::any_of(all,
			[](auto& s)
			{
				if (!s.starts_with('{')) return false;
				auto section = decorator(s, 0).section;
				return section == "explicit" || section == "desecrated" || section == "fractured" ||
				       section == "crafted" || section == "mutated";
			});
		unsigned group{};
		while (!all.empty())
		{
			all = all.subspan(1);
			auto end = std::ranges::find(all, "--------") - all.begin();
			if (!section(item, all.first(end), group, decorated, book, evaluate)) return {};
			all = all.subspan(end);
		}
		identity(item, book, evaluate);
		properties(item, purpose);
		if (evaluate) profiles(item, book, recipes);
		return item;
	}
} // namespace retinue::service::trade
