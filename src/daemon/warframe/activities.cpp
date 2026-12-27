module;
#include <algorithm>
#include <array>
#include <initializer_list>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.world;
import retinue.compute;
import retinue.daemon.query;
import retinue.daemon.documents_p;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service::world_data
{
	using query::Cell;
	using namespace std::string_view_literals;

	Answer teshin(compute::Team& team, ReadDataset const& op, Cursor cursor)
	{
		struct Offer
		{
			std::string_view name;
			std::uint64_t cost;
		};
		// WFCD Steel Path offerings. Rotation zero began Monday 2020-11-16 UTC.
		static constexpr Offer rotating[]{{"Umbra Forma Blueprint", 150}, {"50,000 Kuva", 55}, {"Kitgun Riven Mod", 75},
			{"3x Forma", 75}, {"Zaw Riven Mod", 75}, {"30,000 Endo", 150}, {"Rifle Riven Mod", 75},
			{"Shotgun Riven Mod", 75}};
		static constexpr Offer always[]{{"Veiled Riven Cipher", 20}, {"Bishamo Pauldrons Blueprint", 15},
			{"Bishamo Cuirass Blueprint", 25}, {"Bishamo Helmet Blueprint", 20}, {"Bishamo Greaves Blueprint", 25},
			{"10k Kuva", 15}, {"Primary Arcane Adapter", 15}, {"Secondary Arcane Adapter", 15}, {"Relic Pack", 15},
			{"Stance Forma Blueprint", 10}, {"Trio Orbit Ephemera", 3}, {"Crania Ephemera", 85}, {"Counterbalance", 35},
			{"Noggle Statue - Teshin", 35}, {"Gauss in Action Glyph", 15}, {"Grendel in Action Glyph", 15},
			{"Protea in Action Glyph", 15}, {"Orokin Tea Set", 15}, {"Xaku in Action Glyph", 15}};
		constexpr std::uint64_t anchor = 1605484800000, week = 604800000;
		if (op.as_of_ms < anchor || op.as_of_ms > 253402300799999ULL) return std::unexpected(Fault::invalid);
		auto ordinal = (op.as_of_ms - anchor) / week;
		auto start = anchor + ordinal * week;
		std::array<Offer, 1 + std::size(always)> offers{rotating[ordinal % std::size(rotating)]};
		std::ranges::copy(always, offers.begin() + 1);
		return query::read(team, op, cursor, offers,
			[&](Offer const& offer)
			{
				bool weekly = &offer == offers.data();
				return std::array<Cell, 6>{weekly ? "weekly"sv : offer.name, offer.name, offer.cost,
					weekly ? "weekly"sv : "evergreen"sv, weekly ? Cell(start) : Cell{},
					weekly ? Cell(start + week) : Cell{}};
			});
	}

	namespace
	{
		std::string_view first(yyjson_val* obj, std::initializer_list<char const*> keys)
		{
			for (auto key : keys)
				if (auto value = field(obj, key); !value.empty()) return value;
			return {};
		}

		std::string label(std::string_view code)
		{
			code.remove_prefix(code.find_last_of('/') + 1);
			for (auto prefix : {"SORTIE_BOSS_"sv, "SORTIE_MODIFIER_"sv, "FC_"sv, "CST_"sv, "CET_"sv, "DT_"sv})
				if (code.starts_with(prefix)) code.remove_prefix(prefix.size());
			std::string result;
			bool first = true, lower = false;
			for (auto c : code)
			{
				if (c == '_')
				{
					result += ' ';
					first = true;
					continue;
				}
				if (!first && c >= 'A' && c <= 'Z' && lower)
				{
					result += ' ';
					first = true;
				}
				result += !first && c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c;
				lower = c >= 'a' && c <= 'z';
				first = false;
			}
			return result;
		}

		std::string location(Nodes const& nodes, std::string_view code)
		{
			if (nodes)
				if (auto it = nodes->find(code); it != nodes->end()) return it->second.name;
			return std::string(code);
		}

		void append(std::string& line, std::string_view part)
		{
			if (part.empty()) return;
			if (!line.empty()) line += " | ";
			line += part;
		}

		std::string faction(Labels const& terms, std::string_view code)
		{
			if (auto* entry = terms.find(code, Vocabulary::faction)) return entry->name;
			return label(code);
		}

		std::string item_path(std::string_view key)
		{
			std::string path(key);
			if (auto marker = path.find("/StoreItems/"); marker != path.npos)
				path.erase(marker, "/StoreItems"sv.size());
			return path;
		}

		std::string reward(Labels const& terms, ItemPin const& catalog, yyjson_val* obj)
		{
			auto name = [&](std::string_view key)
			{
				if (auto* term = terms.find(key)) return term->name;
				if (catalog)
					if (auto it = catalog->definitions.find(item_path(key)); it != catalog->definitions.end())
						return it->second->name;
				return std::string(key);
			};
			std::string line = name(field(obj, "itemString"));
			auto items = yyjson_arr_iter_with(yyjson_obj_get(obj, "items"));
			while (auto* item = yyjson_arr_iter_next(&items)) append(line, name(text(item)));
			auto counted = yyjson_arr_iter_with(yyjson_obj_get(obj, "countedItems"));
			while (auto* item = yyjson_arr_iter_next(&counted))
			{
				auto part = name(field(item, "ItemType"));
				if (part.empty()) continue;
				if (auto* amount = yyjson_obj_get(item, "ItemCount"); yyjson_is_uint(amount))
					part += std::format(" x{}", yyjson_get_uint(amount));
				append(line, part);
			}
			if (auto credits = yyjson_get_uint(yyjson_obj_get(obj, "credits")))
				append(line, std::format("{} credits", credits));
			return line;
		}

		std::string progress(yyjson_val* obj, bool invasion)
		{
			auto* count = yyjson_obj_get(obj, "Count");
			auto* goal = yyjson_obj_get(obj, "Goal");
			if (!yyjson_is_int(count) || !yyjson_is_uint(goal)) return {};
			auto required = yyjson_get_uint(goal);
			if (!invasion) return std::format("{}/{}", yyjson_get_sint(count), required);
			bool defending = yyjson_get_sint(count) < 0;
			auto magnitude = std::uint64_t(yyjson_get_sint(count));
			return std::format("{} {}/{}{}", defending ? "defender" : "attacker", defending ? 0 - magnitude : magnitude,
				required, yyjson_get_bool(yyjson_obj_get(obj, "Completed")) ? " (complete)" : "");
		}

		std::string_view announcement(yyjson_val* row, std::string_view language)
		{
			std::string_view fallback;
			auto it = yyjson_arr_iter_with(yyjson_obj_get(row, "Messages"));
			while (auto* entry = yyjson_arr_iter_next(&it))
			{
				auto value = field(entry, "Message");
				if (value.empty()) continue;
				if (field(entry, "LanguageCode") == language) return value;
				if (fallback.empty()) fallback = value;
			}
			return fallback;
		}

		struct Entry
		{
			yyjson_val* data{};
			std::string id, name, node, mission, faction, defender, stages, modifiers, tier;
			std::map<std::string_view, std::string> descriptions;
			std::string_view stock, item;
			std::uint64_t start{}, end{};
			yyjson_val* season{};
			std::optional<std::uint64_t> amount, day;
			World::Loadout const* loadout{};
		};

		std::string detailed(Term const* entry, std::string name)
		{
			if (entry && !entry->description.empty()) name += " - " + entry->description;
			return name;
		}

		bool personal_modifiers(Entry& e, Labels const& terms)
		{
			auto* variables = yyjson_obj_get(e.data, "Variables");
			if (!variables) return true;
			if (!yyjson_is_arr(variables) || yyjson_arr_size(variables) > 128) return false;
			std::map<std::string, unsigned> counts;
			auto list = yyjson_arr_iter_with(variables);
			while (auto* key = yyjson_arr_iter_next(&list))
			{
				if (text(key).empty()) return false;
				++counts[terms.name(text(key))];
			}
			list = yyjson_arr_iter_with(variables);
			while (auto* key = yyjson_arr_iter_next(&list))
			{
				auto name = terms.name(text(key));
				if (counts[name] > 1) name += std::format(" [{}]", text(key));
				append(e.descriptions["personal_modifiers"], name);
				append(e.descriptions["modifier_details"], detailed(terms.find(text(key)), std::move(name)));
			}
			return true;
		}

		bool challenge(Entry& e, yyjson_val* stage, std::string title, Labels const& terms)
		{
			auto side = faction(terms, field(stage, "faction"));
			if (!side.empty()) title += " (" + side + ")";
			auto* levels = yyjson_obj_get(stage, "difficulties");
			if (levels && (!yyjson_is_arr(levels) || yyjson_arr_size(levels) > 16)) return false;
			yyjson_val* normal = nullptr;
			auto list = yyjson_arr_iter_with(levels);
			while (auto* level = yyjson_arr_iter_next(&list))
			{
				if (!yyjson_is_obj(level)) return false;
				auto type = field(level, "type");
				if (type == "CD_NORMAL" || (!normal && type != "CD_HARD")) normal = level;
			}
			auto add = [&](std::string_view group, std::string_view prefix, std::string_view key)
			{
				auto name = terms.name(key);
				append(e.descriptions[group], name);
				title += std::format("; {}: {}", prefix, detailed(terms.find(key), std::move(name)));
			};
			if (auto code = field(normal, "deviation"); !code.empty()) add("deviations", "Deviation", code);

			// Hard mode can repeat normal risks in any order. Only additional
			// identities are elite risks, even when two labels happen to match.
			std::set<std::string_view> seen;
			auto risks = [&](yyjson_val* level, bool elite)
			{
				auto* values = yyjson_obj_get(level, "risks");
				if (!values) return true;
				if (!yyjson_is_arr(values) || yyjson_arr_size(values) > 128) return false;
				auto it = yyjson_arr_iter_with(values);
				while (auto* value = yyjson_arr_iter_next(&it))
				{
					auto key = text(value);
					if (key.empty()) return false;
					if (seen.insert(key).second)
						add(elite ? "elite_risks" : "risks", elite ? "Elite risk" : "Risk", key);
				}
				return true;
			};
			if (!risks(normal, false)) return false;
			list = yyjson_arr_iter_with(levels);
			while (auto* level = yyjson_arr_iter_next(&list))
				if (field(level, "type") == "CD_HARD" && !risks(level, true)) return false;
			append(e.descriptions["mission_details"], title);
			return true;
		}

		bool describe(
			Entry& e, std::string_view kind, Nodes const& nodes, Labels const& terms, std::string_view language)
		{
			auto* obj = e.data;
			auto* info = yyjson_obj_get(obj, "MissionInfo");
			auto code = first(obj, {"Node", "Location"});
			if (code.empty()) code = first(info, {"location", "node"});
			e.node = location(nodes, code);
			if (kind == "announcements")
			{
				e.start = timestamp(obj, "EventStartDate");
				if (!e.start) e.start = timestamp(obj, "Date");
				e.end = timestamp(obj, "EventEndDate");
			}
			if (!e.start) e.start = timestamp(obj, "Activation");
			if (!e.start) e.start = timestamp(obj, "StartDate");
			if (!e.start) e.start = timestamp(obj, "startDate");
			if (!e.end) e.end = timestamp(obj, "Expiry");
			if (!e.end) e.end = timestamp(obj, "EndDate");
			if (!e.end) e.end = timestamp(obj, "endDate");
			if (e.end && e.start >= e.end) return false;
			e.id = field(yyjson_obj_get(obj, "_id"), "$oid");
			if (e.id.empty()) e.id = field(obj, "_id");
			e.item = first(obj, {"StoreItem", "TypeName", "ItemType"});
			auto name = first(
				obj, {"Name", "Character", "Boss", "Tag", "Type", "UpgradeType", "LocTag", "State", "AffiliationTag",
						 "PVPMode", "Category", "AgentType", "SaleType", "LastCompletedTargetType"});
			if (name.empty()) name = e.item;
			if (e.id.empty())
			{
				if (!name.empty() || !code.empty()) e.id = std::format("{}:{}:{}", name, code, e.start);
				else if (e.start) e.id = std::to_string(e.start);
			}
			e.name = name.starts_with('/') || name.contains('_') ? label(name) : std::string(name);
			if (auto* term = terms.find(name)) e.name = term->name;
			e.faction = faction(terms, field(obj, "Faction"));
			if (kind == "announcements")
			{
				auto msg = announcement(obj, language);
				if (!msg.empty()) e.name = terms.name(msg);
				for (auto key : {"Priority", "Community", "MobileOnly"})
					if (yyjson_get_bool(yyjson_obj_get(obj, key))) append(e.descriptions["flags"], label(key));
			}
			else if (kind == "alerts")
			{
				if (!yyjson_is_obj(info)) return false;
				e.mission = mission(first(info, {"missionType", "MissionType"}), {});
				e.faction = faction(terms, field(info, "faction"));
				if (!e.mission.empty()) e.name = e.mission;
			}
			else if (kind == "invasions")
			{
				e.faction = faction(terms, first(obj, {"AttackerFaction", "Faction"}));
				if (e.faction.empty())
					e.faction = faction(terms, field(yyjson_obj_get(obj, "AttackerMissionInfo"), "faction"));
				e.defender = faction(terms, field(obj, "DefenderFaction"));
				if (e.defender.empty())
					e.defender = faction(terms, field(yyjson_obj_get(obj, "DefenderMissionInfo"), "faction"));
				e.descriptions["progress"] = progress(obj, true);
				if (!e.faction.empty() && !e.defender.empty()) e.name = e.faction + " vs " + e.defender;
			}
			else if (kind == "voidstorms") e.name = e.tier = tier(field(obj, "ActiveMissionTier"));
			else if (kind == "prime-vault")
			{
				e.name = "Prime Resurgence";
				// The schedule can contain years of expired offers and future previews.
				auto* visits = yyjson_obj_get(obj, "ScheduleInfo");
				auto it = yyjson_arr_iter_with(visits);
				while (auto* visit = yyjson_arr_iter_next(&it))
				{
					auto end = timestamp(visit, "Expiry");
					if (end ? end != e.end : yyjson_arr_size(visits) != 1) continue;
					auto code = field(visit, "FeaturedItem");
					if (code.empty()) continue;
					e.descriptions["featured"] = terms.name(code);
					break;
				}
			}
			else if (kind == "baro" && name.empty()) e.name = "Baro Ki'Teer";
			else if (kind == "syndicate-missions")
			{
				if (auto* entry = terms.find(field(obj, "Tag"), Vocabulary::syndicate)) e.name = entry->name;
				auto list = yyjson_arr_iter_with(yyjson_obj_get(obj, "Nodes"));
				while (auto* n = yyjson_arr_iter_next(&list)) append(e.node, location(nodes, text(n)));
			}
			else if (kind == "archimedea" || kind == "sorties" || kind == "lite-sorties")
			{
				if (kind == "archimedea")
				{
					auto type = field(obj, "Type");
					if (type.empty()) return false;
					if (type == "CT_LAB") e.name = "Deep Archimedea";
					if (type == "CT_HEX") e.name = "Temporal Archimedea";
					e.descriptions["archimedea"] = type == "CT_LAB" ? "Deep" : type == "CT_HEX" ? "Temporal" : type;
					if (!personal_modifiers(e, terms)) return false;
				}
				else if (auto* boss = terms.find(field(obj, "Boss"), Vocabulary::sortie))
				{
					e.name = boss->name;
					if (e.faction.empty()) e.faction = boss->faction;
				}
				auto* list = yyjson_obj_get(obj, kind == "sorties" ? "Variants" : "Missions");
				if (list && (!yyjson_is_arr(list) || yyjson_arr_size(list) > 128)) return false;
				auto it = yyjson_arr_iter_with(list);
				while (auto* stage = yyjson_arr_iter_next(&it))
				{
					if (!yyjson_is_obj(stage)) return false;
					auto m = mission(first(stage, {"missionType", "MissionType"}), {});
					auto at = first(stage, {"node", "Node"});
					if (!at.empty()) m += " @ " + location(nodes, at);
					append(e.stages, m);
					if (kind == "archimedea")
					{
						if (!challenge(e, stage, std::move(m), terms)) return false;
						continue;
					}
					auto code = first(stage, {"modifierType", "ModifierType", "Modifier"});
					if (code.empty()) continue;
					auto* entry = terms.find(code, Vocabulary::sortie);
					auto modifier = entry ? entry->name : label(code);
					append(e.modifiers, modifier);
					append(e.descriptions["modifier_details"], detailed(entry, std::move(modifier)));
				}
			}
			else if (kind == "goals")
			{
				if (auto key = first(obj, {"Desc", "ToolTip", "Tag"}); !key.empty()) e.name = terms.name(key);
				e.descriptions["progress"] = progress(obj, false);
			}
			else if (kind == "global-upgrades")
			{
				auto key = first(obj, {"Upgrade", "UpgradeType", "Type"});
				auto upgrade = terms.name(key, Vocabulary::upgrade);
				e.descriptions["summary"] = upgrade;
				auto title = first(obj, {"LocTag", "Desc", "Name", "Operation"});
				if (!title.empty()) e.name = terms.name(title);
				else if (!upgrade.empty()) e.name = upgrade;
			}
			else if (kind == "in-game-market")
			{
				auto* landing = yyjson_obj_get(obj, "LandingPage");
				auto it = yyjson_arr_iter_with(yyjson_obj_get(landing, "Categories"));
				while (auto* category = yyjson_arr_iter_next(&it))
				{
					auto key = field(category, "Name");
					auto code = field(category, "CategoryName");
					if (auto* entry = terms.find(key)) append(e.descriptions["summary"], entry->name);
					else if (!code.empty() && (key.empty() || key.starts_with('/')))
						append(e.descriptions["summary"], label(code));
					else append(e.descriptions["summary"], key);
				}
			}
			else if (kind == "descents")
			{
				auto it = yyjson_arr_iter_with(yyjson_obj_get(obj, "Challenges"));
				while (auto* row = yyjson_arr_iter_next(&it))
				{
					auto type = label(field(row, "Type"));
					auto modifier = terms.name(field(row, "Challenge"));
					append(e.descriptions["summary"], modifier.empty() ? type : type + ": " + modifier);
				}
			}
			if (e.name.empty()) e.name = e.node.empty() ? std::string(kind) : e.node;
			return true;
		}

		bool days(std::vector<Entry>& rows, Entry const& season, Labels const& terms)
		{
			auto* value = yyjson_obj_get(season.data, "Season");
			auto* list = yyjson_obj_get(season.data, "Days");
			if ((!yyjson_is_str(value) && !yyjson_is_uint(value)) || !yyjson_is_arr(list) ||
				yyjson_arr_size(list) > 366)
				return false;
			auto name = yyjson_is_uint(value) ? std::to_string(yyjson_get_uint(value)) : label(text(value));
			auto it = yyjson_arr_iter_with(list);
			while (auto* day = yyjson_arr_iter_next(&it))
			{
				auto number = timestamp(day, "day");
				if (!number || !yyjson_is_arr(yyjson_obj_get(day, "events"))) return false;
				auto& e = rows.emplace_back();
				e.data = day;
				e.season = value;
				e.day = number;
				e.start = season.start;
				e.end = season.end;
				e.name = std::format("{} day {}", name, number);
				e.id = std::format(
					"{}:{}:{}", yyjson_is_str(value) ? text(value) : std::string_view(name), season.start, number);
				auto events = yyjson_arr_iter_with(yyjson_obj_get(day, "events"));
				while (auto* event = yyjson_arr_iter_next(&events))
				{
					auto type = label(field(event, "type"));
					auto key = first(event, {"challenge", "reward", "upgrade"});
					if (!type.empty() && !key.empty()) type += ": ";
					append(e.descriptions["summary"], type + terms.name(key));
				}
			}
			return true;
		}

		bool offer_list(std::vector<Entry>& rows, Entry& trader, yyjson_val* list, std::string_view stock,
			bool inventory, Labels const& terms)
		{
			if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 4096) return false;
			trader.amount = trader.amount.value_or(0) + yyjson_arr_size(list);
			if (!inventory) return true;
			auto it = yyjson_arr_iter_with(list);
			while (auto* offer = yyjson_arr_iter_next(&it))
			{
				auto item = field(offer, "ItemType");
				if (item.empty()) return false;
				auto& e = rows.emplace_back();
				e.data = offer;
				e.id = std::format("{}:{}:{}", trader.id, stock, item);
				e.stock = stock;
				e.item = item;
				if (auto* entry = terms.find(item)) e.name = entry->name;
				else e.name = label(item);
				e.start = trader.start;
				e.end = trader.end;
			}
			return true;
		}

		bool offers(std::vector<Entry>& rows, Entry& trader, bool vault, bool inventory, Labels const& terms)
		{
			auto add = [&](char const* key, std::string_view stock)
			{
				auto* list = yyjson_obj_get(trader.data, key);
				return !list || offer_list(rows, trader, list, stock, inventory, terms);
			};
			if (!add("Manifest", "rotation")) return false;
			if (vault && (!add("EvergreenManifest", "evergreen") || !add("PrimeLegendsManifest", "legends")))
				return false;
			if (!vault && !trader.amount && !add("Inventory", "rotation")) return false;
			// A scheduled visit need not advertise inventory yet.
			if (inventory) return trader.amount.has_value();
			rows.push_back(std::move(trader));
			return true;
		}

		bool collect(std::vector<Entry>& rows, query::Dataset const& table, yyjson_val* root, Nodes const& nodes,
			Labels const& terms, std::string_view language)
		{
			auto kind = table.name;
			if (kind == "archimedea-personal") kind = "archimedea";
			if (kind == "trader-items")
			{
				Entry trader;
				trader.id = "trader";
				return offer_list(rows, trader, root, "rotation", true, terms);
			}
			if (kind == "meta")
			{
				for (auto key :
					{"BuildLabel", "Version", "MobileVersion", "ForceLogoutVersion", "Time", "WorldSeed", "Tmp"})
					if (auto* value = yyjson_obj_get(root, key))
					{
						auto& e = rows.emplace_back();
						e.id = e.name = key;
						e.data = value;
					}
				return !rows.empty();
			}
			auto* source = yyjson_obj_getn(root, table.section.data(), table.section.size());
			if (!source || yyjson_is_null(source)) return false;
			bool one = kind == "arbitration" || kind == "season-info" || kind == "in-game-market" ||
			           kind == "library" || kind == "prime-access" || kind == "prime-token";
			if (!one && (!yyjson_is_arr(source) || yyjson_arr_size(source) > 8192)) return false;
			auto list = yyjson_arr_iter_with(source);
			auto count = one ? 1 : yyjson_arr_size(source);
			for (std::size_t i = 0; i < count; ++i)
			{
				Entry e;
				e.data = one ? source : yyjson_arr_iter_next(&list);
				if (kind == "project-pct" || kind == "prime-vault-availabilities" || kind == "prime-token")
				{
					if (!yyjson_is_num(e.data) && !yyjson_is_bool(e.data)) return false;
					e.name = one ? std::string(kind) : std::format("{} {}", kind, i);
				}
				else if (!yyjson_is_obj(e.data) || !describe(e, kind, nodes, terms, language)) return false;
				if (e.id.empty()) e.id = std::format("{}:#{}", kind, i);
				if (kind == "calendar")
				{
					if (!days(rows, e, terms)) return false;
				}
				else if (table.section == "VoidTraders" || table.section == "PrimeVaultTraders")
				{
					if (!offers(rows, e, table.section == "PrimeVaultTraders", kind.ends_with("-items"), terms))
						return false;
				}
				else rows.push_back(std::move(e));
				if (rows.size() > 16384) return false;
			}
			return true;
		}

		Cell project(Entry const& e, std::string_view key, ReadDataset const& op, query::Documents& docs)
		{
			auto* obj = e.data;
			auto* info = yyjson_obj_get(obj, "MissionInfo");
			auto read = [&](char const* field)
			{
				return docs.value(yyjson_obj_get(obj, field), key);
			};
			auto string = [](std::string_view s) -> Cell
			{
				return s.empty() ? Cell{} : Cell(s);
			};
			if (key == "id") return e.id;
			if (key == "name") return e.name;
			if (key == "phase")
			{
				if (e.end && op.as_of_ms >= e.end) return "expired"sv;
				if (e.start > op.as_of_ms) return "upcoming"sv;
				return e.start || e.end ? Cell("active"sv) : Cell{};
			}
			if (key == "starts_ms") return e.start ? Cell(e.start) : Cell{};
			if (key == "expiry_ms") return e.end ? Cell(e.end) : Cell{};
			if (key == "node") return string(e.node);
			if (key == "tier") return string(e.tier);
			if (key == "mission") return string(e.mission);
			if (key == "faction" || key == "attacker") return string(e.faction);
			if (key == "defender") return string(e.defender);
			if (key == "count") return read("Count");
			if (key == "goal") return read("Goal");
			if (key == "completed") return read("Completed");
			if (key == "attacker_reward") return read("AttackerReward");
			if (key == "defender_reward") return read("DefenderReward");
			if (key == "min_level") return docs.value(yyjson_obj_get(info, "minEnemyLevel"), key);
			if (key == "max_level") return docs.value(yyjson_obj_get(info, "maxEnemyLevel"), key);
			if (key == "reward") return info ? docs.value(yyjson_obj_get(info, "missionReward"), key) : read("Reward");
			if (key == "link")
			{
				auto url = first(obj, {"Prop", "Link"});
				if (url.empty()) url = field(yyjson_arr_get_first(yyjson_obj_get(obj, "Links")), "Link");
				return string(url);
			}
			if (key == "priority") return read("Priority");
			if (key == "stages") return string(e.stages);
			if (key == "modifiers") return string(e.modifiers);
			if (key == "type") return read("Type");
			if (key == "seed") return read("RandomSeed");
			if (key == "missions") return read("Missions");
			if (key == "variables") return read("Variables");
			if (auto* week = e.loadout)
			{
				if (key == "loadout_status") return week->status;
				if (key == "loadout_warning") return string(week->warning);
				if (key == "loadout_seed") return week->seed ? Cell(std::int64_t(*week->seed)) : Cell{};
				if (key == "offline") return week->offline;
				if (auto it = week->choices.find(key); it != week->choices.end()) return string(it->second);
			}
			if (key == "season") return docs.value(e.season, key);
			if (key == "day") return *e.day;
			if (key == "events") return read("events");
			if (key == "item") return string(e.item);
			if (key == "items") return e.amount ? Cell(*e.amount) : Cell{};
			if (key == "stock") return e.stock;
			bool vault = op.dataset == "prime-vault-items";
			if (key == "credits") return vault ? Cell{} : read("RegularPrice");
			if (key == "ducats") return vault ? Cell{} : read("PrimePrice");
			if (key == "aya") return vault ? read("RegularPrice") : Cell{};
			if (key == "regal_aya") return vault ? read("PrimePrice") : Cell{};
			if (key == "sale_price") return read(op.dataset == "flash-sales" ? "PremiumOverride" : "SalePrice");
			if (key == "original_price") return read("OriginalPrice");
			if (key == "discount") return read("Discount");
			if (key == "sold") return read("AmountSold");
			if (key == "total") return read("AmountTotal");
			if (key == "details" || key == "data" || key.starts_with("data.")) return docs.value(obj, key);
			if (auto it = e.descriptions.find(key); it != e.descriptions.end()) return string(it->second);
			return {};
		}
	} // namespace

	Answer activities(compute::Team& team, ReadDataset const& op, query::Scan& scan, yyjson_val* root,
		Nodes const& nodes, Labels const& terms, ItemPin const& catalog, ModPin const& mods,
		std::span<World::Loadout const> weeks)
	{
		std::vector<Entry> rows;
		if (!collect(rows, *query::dataset(op.dataset), root, nodes, terms, op.language.empty() ? "en"sv : op.language))
			return std::unexpected(Fault::provider);
		if (op.dataset == "archimedea-personal")
		{
			// Both projections walk the same Conquests array, before filtering,
			// ordering or paging. The type alone is not a unique week ID.
			if (weeks.size() != rows.size()) return std::unexpected(Fault::provider);
			for (std::size_t i = 0; i < rows.size(); ++i) rows[i].loadout = &weeks[i];
		}
		std::map<std::string, unsigned> ids;
		for (auto& row : rows)
		{
			if (op.dataset == "invasions")
			{
				row.descriptions["attacker_reward_text"] =
					reward(terms, catalog, yyjson_obj_get(row.data, "AttackerReward"));
				row.descriptions["defender_reward_text"] =
					reward(terms, catalog, yyjson_obj_get(row.data, "DefenderReward"));
			}
			else if (op.dataset == "alerts" || op.dataset == "goals")
			{
				auto* info = yyjson_obj_get(row.data, "MissionInfo");
				row.descriptions["reward_text"] = reward(terms, catalog,
					op.dataset == "alerts" ? yyjson_obj_get(info, "missionReward") :
											 yyjson_obj_get(row.data, "Reward"));
			}
			if (!row.item.empty() && (catalog || mods))
			{
				auto path = item_path(row.item);
				if (catalog && !terms.find(row.item))
					if (auto it = catalog->definitions.find(path); it != catalog->definitions.end())
						row.name = it->second->name;
				if (mods)
					if (auto it = mods->entries.find(path); it != mods->entries.end())
					{
						auto const& mod = it->second;
						row.name = mod.name;
						auto& summary = row.descriptions["mod"];
						append(summary, mod.rarity);
						append(summary, mod.polarity);
						if (mod.base) append(summary, std::format("drain {}", *mod.base));
						if (mod.limit) append(summary, std::format("max rank {}", *mod.limit));
					}
			}
			auto& count = ids[row.id];
			if (++count == 1) continue;
			auto base = std::move(row.id);
			do row.id = std::format("{}#{}", base, count++);
			while (!ids.try_emplace(row.id, 1).second);
		}
		query::Documents docs;
		return query::read_fields(
			team, op, scan, rows, [&](Entry const& e, query::Field const& f) { return project(e, f.name, op, docs); });
	}
} // namespace retinue::service::world_data
