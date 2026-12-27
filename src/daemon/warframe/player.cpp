module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <expected>
#include <format>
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

module retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.daemon.query;
import retinue.daemon.products;
import retinue.daemon.warframe.catalog;
import retinue.daemon.documents_p;
import retinue.document;
import retinue.player.archive;

namespace retinue::service
{
	namespace
	{
		using Text = std::string_view;
		using Value = yyjson_mut_val*;
		using query::Cell;
		using namespace std::string_view_literals;

		Text text(Value value)
		{
			return yyjson_mut_is_str(value) ? Text{yyjson_mut_get_str(value), yyjson_mut_get_len(value)} : Text{};
		}

		Value field(Value value, Text name)
		{
			return yyjson_mut_obj_getn(value, name.data(), name.size());
		}

		void members(Value parent, auto visit)
		{
			auto it = yyjson_mut_obj_iter_with(parent);
			while (auto* key = yyjson_mut_obj_iter_next(&it)) visit(text(key), yyjson_mut_obj_iter_get_val(key));
		}
		void elements(Value parent, auto visit)
		{
			auto it = yyjson_mut_arr_iter_with(parent);
			unsigned i = 0;
			while (auto* entry = yyjson_mut_arr_iter_next(&it)) visit(i++, entry);
		}

		std::string identifier(Value node)
		{
			if (yyjson_mut_is_obj(node))
			{
				auto* oid = field(node, "$oid");
				node = oid ? oid : field(node, "$numberLong");
			}
			if (yyjson_mut_is_uint(node)) return std::to_string(yyjson_mut_get_uint(node));
			return std::string(text(node));
		}

		Text classify(Text collection, Value row)
		{
			if (!yyjson_mut_is_obj(row)) return {};
			static constexpr std::pair<Text, Text> kinds[] = {{"Upgrades", "player_upgrade"},
				{"RawUpgrades", "player_upgrade"}, {"XPInfo", "player_mastery"}, {"PendingRecipes", "player_recipe"},
				{"Missions", "player_mission"}, {"Affiliations", "player_affiliation"},
				{"FocusUpgrades", "player_focus_upgrade"}, {"Boosters", "player_booster"},
				{"ChallengeProgress", "player_challenge"}};
			for (auto [key, kind] : kinds)
				if (collection == key) return kind;
			if (text(field(row, "ItemType")).empty()) return {};
			static constexpr Text equipment[] = {"Suits", "LongGuns", "Pistols", "Melee", "Ships", "Scoops",
				"Sentinels", "SentinelWeapons", "KubrowPets", "SpaceSuits", "SpaceMelee", "SpaceGuns", "OperatorAmps",
				"OperatorSuits", "Hoverboards", "MoaPets", "DataKnives", "CrewShips", "CrewShipHarnesses",
				"CrewShipSalvagedWeapons", "CrewShipWeapons", "MechSuits", "Robotics", "DrifterMelee", "Horses",
				"Motorcycles"};
			if (std::ranges::contains(equipment, collection)) return "player_equipment";
			if (field(row, "ItemId"))
			{
				if (yyjson_mut_is_arr(field(row, "Configs")))
					for (auto key : {"XP", "UpgradeVer", "Features", "Polarized", "Polarity", "ModSlotPurchases"})
						if (field(row, key)) return "player_equipment";
				return "player_item";
			}
			return field(row, "ItemCount") ? "player_stack" : "";
		}

		struct Record
		{
			Text type;
			std::string origin;
			Value raw, typed;
			Text source;
		};

		// Build the heterogeneous projection only for a player query. Ownership is
		// request-local: no JSON tree or references to it escape the worker.
		struct PlayerRows
		{
			json::Document doc;
			Stock const& stock;
			bool typed, raw, both, search_sources;
			std::vector<Record> rows;
			std::map<std::string, std::pair<Text, Value>, std::less<>> items;
			std::map<std::string, Value, std::less<>> mods, equipped;
			std::set<std::string, std::less<>> active;
			std::deque<std::string> strings;
			bool invalid{};

			PlayerRows(Stock const& stock, Text view)
				: stock(stock), typed(view != "raw"), raw(view != "typed"), both(view == "both"),
				  search_sources(view == "raw" || view == "both")
			{
			}

			Value copy(Value item)
			{
				return yyjson_mut_val_mut_copy(doc.doc, item);
			}
			Value object()
			{
				return yyjson_mut_obj(doc.doc);
			}
			Value parse(Text bytes)
			{
				if (bytes.empty()) return nullptr;
				std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> src(
					yyjson_read(bytes.data(), bytes.size(), YYJSON_READ_BIGNUM_AS_RAW), yyjson_doc_free);
				if (!src) return nullptr;
				return yyjson_val_mut_copy(doc.doc, yyjson_doc_get_root(src.get()));
			}
			void add(Value dest, Text key, Value v)
			{
				if (v) yyjson_mut_obj_add(dest, yyjson_mut_strncpy(doc.doc, key.data(), key.size()), v);
			}
			void str(Value dest, Text key, Text s)
			{
				if (!s.empty()) add(dest, key, yyjson_mut_strncpy(doc.doc, s.data(), s.size()));
			}
			void num(Value dest, Text key, std::uint64_t n)
			{
				add(dest, key, yyjson_mut_uint(doc.doc, n));
			}
			void flag(Value dest, Text key, bool b)
			{
				add(dest, key, yyjson_mut_bool(doc.doc, b));
			}
			void alias(Value dest, Value src, Text to, Text from)
			{
				if (auto* v = field(src, from); v && !field(dest, to)) add(dest, to, copy(v));
			}
			void record(Text kind, std::string path, Value data, Value fields, Text source = "inventory")
			{
				if (rows.size() >= 500000)
				{
					invalid = true;
					return;
				}
				rows.push_back({kind, std::move(path), data, fields, source});
			}
			void emit(Text kind, Text collection, std::string path, Value node, Value projection)
			{
				if (raw && (!typed || both || kind.empty()))
				{
					auto r = object();
					str(r, "collection", collection);
					str(r, "id", "raw:" + path);
					alias(r, node, "xp", "XP");
					alias(r, node, "item_type", "ItemType");
					alias(r, node, "count", "ItemCount");
					for (auto key : {"ItemName", "Name", "Tag", "ItemType"}) alias(r, node, "name", key);
					str(r, "path", path);
					record("player_raw", "inventory." + path, node, r);
				}
				if (typed && !kind.empty())
				{
					if (!field(projection, "id")) str(projection, "id", path);
					if (!field(projection, "collection")) str(projection, "collection", collection);
					record(kind, "inventory." + path, node, projection);
				}
			}

			Value profile(Value envelope)
			{
				auto p = object();
				str(p, "id", "profile");
				if (auto& value = stock.profile)
				{
					str(p, "player_name", value->name);
					str(p, "name", value->name.empty() ? "Profile" : value->name);
					str(p, "last_region_played", value->region);
					auto count = [&](Text key, auto v)
					{
						if (v) num(p, key, *v);
					};
					count("player_level", value->level);
					count("regular_credits", value->credits);
					count("premium_credits", value->platinum);
					count("premium_credits_free", value->personal_platinum);
					count("fusion_points", value->endo);
					count("trades_remaining", value->trades);
					count("daily_focus", value->focus);
					num(p, "pending", value->pending.size());
				}
				members(field(envelope, "profile"),
					[&](Text key, Value v)
					{
						if (!field(p, key)) add(p, key, copy(v));
					});
				return p;
			}

			void select_loadouts(Value root)
			{
				auto* ids = field(root, "CurrentLoadOutIds");
				auto select = [&](this auto const& visit, auto, Value node) -> void
				{
					if (yyjson_mut_is_arr(node)) elements(node, visit);
					else if (auto id = identifier(node); !id.empty()) active.insert(std::move(id));
					else if (yyjson_mut_is_obj(node)) members(node, visit);
				};
				select(0, ids);
			}
			void index(Value root)
			{
				select_loadouts(root);
				members(root,
					[&](Text collection, Value values)
					{
						elements(values,
							[&](unsigned, Value entry)
							{
								auto id = identifier(field(entry, "ItemId"));
								if (!id.empty()) items.try_emplace(id, collection, entry);
								if (collection == "Upgrades" && !id.empty()) mods.try_emplace(id, entry);
							});
					});
			}
			void upgrade(Value p, Value entry)
			{
				auto* fingerprint = field(entry, "UpgradeFingerprint");
				if (yyjson_mut_is_str(fingerprint))
				{
					auto* decoded = parse(text(fingerprint));
					if (yyjson_mut_is_obj(decoded)) fingerprint = decoded;
				}
				if (fingerprint) add(p, "fingerprint", copy(fingerprint));
				auto* rank = field(fingerprint, "lvl");
				if (yyjson_mut_is_uint(rank)) num(p, "rank", yyjson_mut_get_uint(rank));
				str(p, "kind",
					yyjson_mut_is_uint(rank)                       ? "ranked" :
					field(fingerprint, "challenge")                ? "challenge" :
					fingerprint && !yyjson_mut_is_obj(fingerprint) ? "unknown" :
																	 "instance");
			}
			void configs(Text collection, std::string const& path, Value row, Value parent)
			{
				auto* configs = field(row, "Configs");
				if (!yyjson_mut_is_arr(configs)) return;
				auto* list = yyjson_mut_arr(doc.doc);
				elements(configs,
					[&](unsigned i, Value config)
					{
						auto p = object();
						auto id = std::string(text(field(parent, "id")));
						str(p, "id", id + ":config:" + std::to_string(i));
						str(p, "equipment_id", id);
						num(p, "config_index", i);
						alias(p, parent, "item_type", "item_type");
						alias(p, config, "name", "Name");
						alias(p, config, "ability_override", "AbilityOverride");
						alias(p, config, "skins", "Skins");
						alias(p, config, "songs", "Songs");
						alias(p, config, "primary_color", "pricol");
						auto* slots = yyjson_mut_arr(doc.doc);
						elements(field(config, "Upgrades"),
							[&](unsigned pos, Value v)
							{
								auto ref = identifier(v);
								if (ref.empty()) return;
								auto& usage = equipped[ref];
								if (!usage) usage = yyjson_mut_arr(doc.doc);
								auto in = object();
								str(in, "equipment_id", id);
								alias(in, p, "config_id", "id");
								num(in, "config_index", i);
								num(in, "slot", pos);
								yyjson_mut_arr_append(usage, in);
								auto slot = object();
								num(slot, "slot", pos);
								if (ref.starts_with('/'))
								{
									str(slot, "kind", "definition");
									str(slot, "item_type", ref);
									num(slot, "rank", 0);
								}
								else
								{
									str(slot, "instance_id", ref);
									if (auto it = mods.find(ref); it != mods.end())
									{
										alias(slot, it->second, "item_type", "ItemType");
										upgrade(slot, it->second);
									}
								}
								yyjson_mut_arr_append(slots, slot);
							});
						num(p, "upgrade_count", yyjson_mut_arr_size(slots));
						add(p, "upgrade_slots", slots);
						emit("player_config", collection, path + ".Configs." + std::to_string(i), config, p);
						yyjson_mut_arr_append(list, p);
					});
				add(parent, "configs", list);
			}
			void loadout(Text group, unsigned index, Value row)
			{
				auto id = identifier(field(row, "ItemId"));
				if (id.empty()) id = "loadout:" + std::string(group) + "#" + std::to_string(index);
				auto path = "raw.LoadOutPresets." + std::string(group) + "." + std::to_string(index);
				auto p = object();
				str(p, "id", id);
				str(p, "group", group);
				auto name = text(field(row, "n"));
				str(p, "name", name.empty() ? group : name);
				alias(p, row, "focus_school", "FocusSchool");
				alias(p, row, "preset_icon", "PresetIcon");
				flag(p, "active", active.contains(id));
				flag(p, "favorite", yyjson_mut_is_true(field(row, "Favorite")));
				auto slots = yyjson_mut_arr(doc.doc);
				members(row,
					[&](Text key, Value value)
					{
						auto ref = identifier(field(value, "ItemId"));
						if (!field(value, "ItemId")) return;
						auto slot = object();
						str(slot, "id", id + ":slot:" + std::string(key));
						str(slot, "slot", key);
						str(slot, "loadout_id", id);
						str(slot, "group", group);
						str(slot, "instance_id", ref);
						alias(slot, value, "config_index", "mod");
						alias(slot, value, "customization_index", "cus");
						alias(slot, value, "hidden", "hide");
						if (auto item = items.find(ref); item != items.end())
						{
							str(slot, "collection", item->second.first);
							alias(slot, item->second.second, "item_type", "ItemType");
						}
						emit("player_loadout_slot", group, path + "." + std::string(key), value, slot);
						yyjson_mut_arr_append(slots, slot);
					});
				add(p, "slots", slots);
				emit("player_loadout", group, path, row, p);
			}

			void entity(Text key, unsigned index, Value row)
			{
				auto path = "raw." + std::string(key) + "." + std::to_string(index);
				auto type = classify(key, row);
				if (type.empty()) return emit({}, key, path, row, nullptr);
				auto p = object();
				static constexpr std::pair<Text, Text> names[] = {{"ItemType", "item_type"}, {"ItemName", "item_name"},
					{"Name", "name"}, {"Tag", "tag"}, {"ItemCount", "count"}, {"XP", "xp"},
					{"UpgradeVer", "upgrade_version"}, {"Features", "feature_flags"}, {"Polarized", "forma_count"},
					{"Polarity", "polarity_overrides"}, {"FocusLens", "focus_lens"}, {"ModularParts", "modular_parts"},
					{"ArchonCrystalUpgrades", "archon_crystal_upgrades"}, {"SkillTree", "skill_tree"},
					{"ModSlotPurchases", "mod_slot_purchases"},
					{"CustomizationSlotPurchases", "customization_slot_purchases"}, {"LastAdded", "last_added"},
					{"UpgradeType", "upgrade_type"}, {"UpgradeFingerprint", "upgrade_fingerprint"},
					{"CompletionDate", "completion_date"}, {"Completes", "completes"}, {"Tier", "tier"},
					{"Title", "title"}, {"Standing", "standing"}, {"Initiated", "initiated"},
					{"FreeFavorsEarned", "free_favors_earned"}, {"FreeFavorsUsed", "free_favors_used"},
					{"WeeklyMissions", "weekly_missions"}, {"Level", "level"}, {"IsUniversal", "is_universal"},
					{"ExpiryDate", "expiry"}, {"Completed", "completed"}, {"Progress", "progress"}};
				for (auto [from, to] : names) alias(p, row, to, from);
				// Only these families define a value when the source omits the field.
				auto zero = [&](Text name)
				{
					if (!field(p, name)) num(p, name, 0);
				};
				if (type == "player_mission")
				{
					zero("completes");
					zero("tier");
				}
				else if (type == "player_affiliation")
				{
					zero("standing");
					zero("title");
				}
				else if (type == "player_focus_upgrade")
				{
					zero("level");
					if (!field(p, "is_universal")) flag(p, "is_universal", false);
				}
				else if (type == "player_mastery") zero("xp");
				else if (type == "player_challenge") zero("progress");
				auto instance = identifier(field(row, "ItemId"));
				str(p, "instance_id", instance);
				auto id = instance;
				if (id.empty())
				{
					for (auto name : {"Tag", "Name", "ItemType"})
						if (auto value = text(field(row, name)); !value.empty())
						{
							id = value;
							break;
						}
					if (!id.empty() && (type == "player_stack" || key == "RawUpgrades"))
						id = std::string(key) + ":" + id;
				}
				str(p, "id", id.empty() ? path : id);
				if (auto* bits = field(row, "Features"); yyjson_mut_is_uint(bits))
				{
					auto flags = yyjson_mut_get_uint(bits);
					auto f = object();
					unsigned known = 0;
					for (auto [bit, name] : std::initializer_list<std::pair<unsigned, Text>>{{1, "double_capacity"},
							 {2, "utility_slot"}, {4, "gravimag"}, {8, "gilded"}, {32, "arcane_slot"},
							 {64, "second_arcane_slot"}, {512, "incarnon_genesis"}, {1024, "valence_swap"}})
					{
						known |= bit;
						flag(f, name, flags & bit);
					}
					add(p, "features", f);
					num(p, "unknown_feature_flags", flags & ~std::uint64_t(known));
				}
				if (key == "RawUpgrades")
				{
					str(p, "kind", "stack");
					num(p, "rank", 0);
				}
				else if (type == "player_upgrade") upgrade(p, row);
				if (type == "player_item" || type == "player_equipment") configs(key, path, row, p);
				if (!field(p, "count") &&
					(type == "player_equipment" || type == "player_item" || type == "player_upgrade"))
					num(p, "count", 1);
				emit(type, key, path, row, p);
			}

			struct Inventory
			{
				Value http{}, native{}, inventory{}, root{};
			};

			Value merge_rows(Text collection, Value previous, Value incoming)
			{
				bool pending = collection == "PendingRecipes";
				if ((!pending && collection != "MiscItems" && collection != "Recipes") ||
					!yyjson_mut_arr_size(previous) || !yyjson_mut_arr_size(incoming))
					return copy(incoming);

				auto key = [&](Value row)
				{
					return pending ? identifier(field(row, "ItemId")) : std::string(text(field(row, "ItemType")));
				};
				auto index = [&](Value rows)
				{
					std::map<std::string, Value, std::less<>> unique;
					elements(rows,
						[&](unsigned, Value row)
						{
							auto id = key(row);
							if (id.empty()) return;
							auto [it, fresh] = unique.try_emplace(std::move(id), row);
							if (!fresh) it->second = nullptr;
						});
					return unique;
				};
				auto owned = [&](Text name)
				{
					if (!pending) return name == "ItemType" || name == "ItemCount";
					static constexpr Text keys[] = {
						"ItemId", "ItemType", "CompletionDate", "TargetItemId", "TargetFingerprint", "IngredientId"};
					return std::ranges::contains(keys, name);
				};

				// The update owns membership. Only an unambiguous match on both sides can
				// inherit extra fields, never an omitted field owned by the update.
				auto before = index(previous);
				auto after = index(incoming);
				auto result = yyjson_mut_arr(doc.doc);
				elements(previous,
					[&](unsigned, Value row)
					{
						auto id = key(row);
						auto prior = before.find(id);
						auto it = after.find(id);
						if (prior == before.end() || !prior->second || it == after.end() || !it->second) return;
						auto merged = copy(it->second);
						members(row,
							[&](Text name, Value value)
							{
								if (!owned(name) && !field(it->second, name)) add(merged, name, copy(value));
							});
						yyjson_mut_arr_append(result, merged);
						after.erase(it);
					});
				elements(incoming,
					[&](unsigned, Value row)
					{
						auto id = key(row);
						if (id.empty() || after.contains(id)) yyjson_mut_arr_append(result, copy(row));
					});
				return result;
			}

			Inventory merged()
			{
				auto source = [&](auto& packed)
				{
					return packed ? parse(player::archive::sanitize(player::archive::unpack(*packed))) : nullptr;
				};
				auto* http = source(stock.http);
				auto* native = source(stock.native);
				if ((stock.http && !http) || (stock.native && !native)) return {};
				auto* inventory = http ? copy(http) : object();
				auto* root = field(inventory, "raw");
				if (!root) add(inventory, "raw", root = object());
				if (!yyjson_mut_is_obj(root)) return {};
				auto* overlay = field(native, "fields");
				if (overlay)
				{
					auto sync = identifier(field(native, "sync"));
					if (sync.empty() || sync != identifier(field(http, "sync"))) return {};
					members(overlay,
						[&](Text key, Value values)
						{
							auto merged = merge_rows(key, field(root, key), values);
							yyjson_mut_obj_remove_keyn(root, key.data(), key.size());
							add(root, key, merged);
						});
				}
				return {http, native, inventory, root};
			}

			bool build(compute::Team& team, Text sources, query::Scan* scan)
			{
				auto [http, native, inventory, root] = merged();
				if (!root) return false;
				static constexpr std::pair<Text, Text> profile_keys[] = {{"PlayerLevel", "player_level"},
					{"RegularCredits", "regular_credits"}, {"PremiumCredits", "premium_credits"},
					{"PremiumCreditsFree", "premium_credits_free"}, {"FusionPoints", "fusion_points"},
					{"TradesRemaining", "trades_remaining"}, {"DailyFocus", "daily_focus"},
					{"FocusCapacity", "focus_capacity"}, {"LastRegionPlayed", "last_region_played"}};
				bool has_profile =
					stock.profile || yyjson_mut_is_obj(field(inventory, "profile")) ||
					std::ranges::any_of(profile_keys, [&](auto pair) { return field(root, pair.first) != nullptr; });
				if (raw && scan)
					members(inventory,
						[&](Text key, Value value)
						{
							if (key == "raw" || key == "index" || (key == "profile" && has_profile)) return;
							emit({}, key, std::string(key), value, nullptr);
						});
				if (has_profile)
				{
					auto p = profile(inventory);
					auto data = object();
					for (auto [key, column] : profile_keys)
						if (auto* value = field(root, key))
						{
							add(data, key, copy(value));
							alias(p, root, column, key);
							if (typed && scan)
								scan->alias("origin", "inventory.profile", "inventory.raw." + std::string(key));
						}
					if (auto* captured = field(inventory, "profile")) add(data, "captured", copy(captured));
					yyjson_mut_obj_remove_key(inventory, "profile");
					add(inventory, "profile", copy(p));
					if (scan) emit("player_profile", "profile", "profile", data, p);
				}
				if (raw)
				{
					auto all = doc.root;
					auto container = [&](Text key, Value value)
					{
						if (!value) return;
						add(all, key, value);
						if (!scan) return;
						auto fields = object();
						str(fields, "id", key);
						str(fields, "name", key);
						record("player_source", std::string(key), value, fields, key);
					};
					auto* other = parse(sources);
					auto* game = field(other, "game");
					if (!yyjson_mut_is_obj(game)) game = object();
					else game = copy(game);
					yyjson_mut_obj_remove_key(game, "running");
					flag(game, "running", !stock.offline);
					container("game", game);
					members(other,
						[&](Text key, Value value)
						{
							if (key != "game" && key != "inventory" && key != "inventory_http" &&
								key != "inventory_native")
								container(key, copy(value));
						});
					container("inventory", inventory);
					container("inventory_http", http);
					container("inventory_native", native);
					// A full watch needs the canonical document, not its searchable entity index.
					if (!scan) return true;
					auto fields = object();
					str(fields, "id", "player");
					str(fields, "name", "Player");
					record("player", "all", all, fields, "all");
				}
				index(root);
				members(root,
					[&](Text key, Value value)
					{
						if (invalid || team.cancelled())
						{
							invalid = true;
							return;
						}
						if (key == "LoadOutPresets" && yyjson_mut_is_obj(value))
						{
							members(value, [&](Text group, Value presets)
								{ elements(presets, [&](unsigned i, Value preset) { loadout(group, i, preset); }); });
						}
						else if ((key == "FocusXP" || key == "PlayerSkills") && yyjson_mut_is_obj(value))
						{
							members(value,
								[&](Text name, Value rank)
								{
									auto p = object();
									auto data = object();
									add(data, name, copy(rank));
									bool skill = key == "PlayerSkills";
									str(p, "id", name);
									str(p, skill ? "skill" : "school", name);
									add(p, skill ? "rank" : "xp", copy(rank));
									emit(skill ? "player_skill" : "player_focus_pool", key,
										"raw." + std::string(key) + "." + std::string(name), data, p);
								});
						}
						else if (yyjson_mut_is_arr(value) && yyjson_mut_arr_size(value))
						{
							elements(value,
								[&](unsigned i, Value entry)
								{
									if (!invalid) entity(key, i, entry);
								});
						}
						else if (raw)
						{
							if (!both && typed && has_profile &&
								std::ranges::any_of(profile_keys, [&](auto pair) { return pair.first == key; }))
								return;
							auto data = object();
							add(data, key, copy(value));
							emit({}, key, "raw." + std::string(key), data, nullptr);
						}
					});
				// Configs can occur on either side of Upgrades in the input.
				// Resolve the reverse edge after all slot references have been seen.
				for (auto& row : rows)
				{
					if (row.type != "player_upgrade") continue;
					auto key = text(field(row.typed, "instance_id"));
					if (key.empty()) key = text(field(row.typed, "item_type"));
					auto found = equipped.find(key);
					flag(row.typed, "equipped", found != equipped.end());
					add(row.typed, "equipped_in",
						found != equipped.end() ? copy(found->second) : yyjson_mut_arr(doc.doc));
				}
				return !invalid;
			}

			Cell scalar(Value v, query::Kind kind)
			{
				if (!v || yyjson_mut_is_null(v)) return {};
				if (kind == query::Kind::text)
				{
					if (yyjson_mut_is_str(v)) return text(v);
					return {};
				}
				if (kind == query::Kind::flag) return yyjson_mut_is_bool(v) ? Cell(yyjson_mut_get_bool(v)) : Cell{};
				if (kind == query::Kind::count)
					return yyjson_mut_is_uint(v) ? Cell(std::uint64_t(yyjson_mut_get_uint(v))) : Cell{};
				if (kind == query::Kind::integer)
					return yyjson_mut_is_int(v) ? Cell(std::int64_t(yyjson_mut_get_sint(v))) : Cell{};
				if (yyjson_mut_is_uint(v)) return std::uint64_t(yyjson_mut_get_uint(v));
				if (yyjson_mut_is_sint(v)) return std::int64_t(yyjson_mut_get_sint(v));
				if (yyjson_mut_is_real(v)) return yyjson_mut_get_real(v);
				if (yyjson_mut_is_bool(v)) return bool(yyjson_mut_get_bool(v));
				if (yyjson_mut_is_str(v)) return text(v);
				std::size_t size{};
				std::unique_ptr<char, decltype(&std::free)> value(yyjson_mut_val_write(v, 0, &size), std::free);
				if (!value) return {};
				return query::Fragment{strings.emplace_back(value.get(), size)};
			}

			Cell value(Record const& r, query::Field const& column, PlayerNames const& labels)
			{
				auto key = column.name;
				if (key == "type") return r.type;
				if (key == "source") return r.source;
				if (key == "representation")
					return r.type == "player_raw" || r.type == "player_source" || r.type == "player" ? "raw"sv :
					                                                                                   "typed"sv;
				if (key == "origin") return Text(r.origin);
				if (key == "path")
					return Text(r.origin).starts_with("inventory.") ? Text(r.origin).substr(10) : Text(r.origin);
				if (key == "live") return !stock.offline;
				if (key == "updated_ms") return stock.observed_at_ms;
				if (key == "content")
				{
					if (r.type == "player" ||
						(r.type == "player_source" &&
							(r.source == "inventory" ||
								(!search_sources && (r.source == "inventory_http" || r.source == "inventory_native")))))
						return {};
					auto& result = strings.emplace_back();
					auto append = [&](Text value)
					{
						if (value.empty()) return;
						if (!result.empty()) result += ' ';
						result += value;
					};
					auto number = [&](auto value)
					{
						char buffer[64];
						auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
						if (error == std::errc{}) append(Text(buffer, end));
					};
					auto visit = [&](this auto const& self, Value node) -> void
					{
						if (yyjson_mut_is_obj(node))
							members(node,
								[&](Text name, Value v)
								{
									append(name);
									self(v);
								});
						else if (yyjson_mut_is_arr(node)) elements(node, [&](unsigned, Value v) { self(v); });
						else if (yyjson_mut_is_bool(node)) append(yyjson_mut_get_bool(node) ? "true" : "false");
						else if (yyjson_mut_is_uint(node)) number(yyjson_mut_get_uint(node));
						else if (yyjson_mut_is_sint(node)) number(yyjson_mut_get_sint(node));
						else if (yyjson_mut_is_real(node)) number(yyjson_mut_get_real(node));
						else if (yyjson_mut_is_raw(node)) append({yyjson_mut_get_raw(node), yyjson_mut_get_len(node)});
						else append(text(node));
					};
					visit(r.raw);
					visit(r.typed);
					return Text(result);
				}
				if (key == "data") return scalar(r.raw, column.type);
				if (key == "typed") return scalar(r.typed, column.type);
				if (key.starts_with("data.") || key.starts_with("typed."))
					return query::Documents::select(key.starts_with("data.") ? r.raw : r.typed,
						key.substr(key.find('.') + 1), [&](Value item) { return scalar(item, column.type); });
				if (key == "name")
				{
					for (auto name : {"name", "item_name"})
						if (auto v = text(field(r.typed, name)); !v.empty()) return v;
					if (auto tag = text(field(r.typed, "tag")); !tag.empty())
						return r.type == "player_mission" ? labels.resolve(tag, true) : tag;
					if (auto item = text(field(r.typed, "item_type")); !item.empty())
						return r.type == "player_raw" ? item : labels.resolve(item, false);
					for (auto name : {"skill", "school", "collection", "id"})
						if (auto v = text(field(r.typed, name)); !v.empty()) return v;
				}
				if (r.type == "player_profile")
				{
					if (key == "level") key = "player_level";
					if (key == "credits") key = "regular_credits";
					if (key == "platinum") key = "premium_credits";
					if (key == "personal_platinum") key = "premium_credits_free";
					if (key == "trades") key = "trades_remaining";
					if (key == "focus") key = "daily_focus";
					if (key == "endo") key = "fusion_points";
					if (key == "region") key = "last_region_played";
				}
				return scalar(field(r.typed, key), column.type);
			}
		};
	} // namespace

	Answer player_projection(
		compute::Team& team, DatasetPage page, WatchPlayer::View view, Stock const* stock, std::string_view sources)
	{
		Stock empty;
		PlayerRows player(stock ? *stock : empty, "raw");
		bool hud = view == WatchPlayer::View::hud;
		if (hud)
		{
			auto* game = player.object();
			auto* collector = player.object();
			player.add(player.doc.root, "game", game);
			player.add(player.doc.root, "collector", collector);
			if (stock && stock->offline) player.str(game, "phase", "stopped");
			else
			{
				auto* report = player.parse(sources);
				auto* session = field(report, "game");
				auto* counters = field(report, "collector");
				auto phase = text(field(session, "phase"));
				auto* running = field(session, "running");
				if (!phase.empty()) player.str(game, "phase", phase);
				else if (yyjson_mut_is_bool(running))
					player.str(game, "phase", yyjson_mut_get_bool(running) ? "game" : "stopped");
				if (auto* pid = field(session, "pid"); yyjson_mut_is_uint(pid))
					player.num(game, "pid", yyjson_mut_get_uint(pid));
				if (auto* active = field(counters, "debug_output_active"); yyjson_mut_is_bool(active))
					player.flag(collector, "debug_output_active", yyjson_mut_get_bool(active));
				if (auto* lines = field(counters, "debug_output_lines_observed"); yyjson_mut_is_uint(lines))
					player.num(collector, "debug_output_lines_observed", yyjson_mut_get_uint(lines));
			}
		}
		else if (stock)
		{
			if (!player.build(team, sources, nullptr)) return std::unexpected(Fault::invalid);
			if (!stock->http)
			{
				auto* counts = player.object();
				for (auto& [item, owned] : stock->counts) player.num(counts, item, owned);
				player.add(field(player.doc.root, "inventory"), "counts", counts);
			}
		}
		else
		{
			// A companion report can precede the first complete inventory.
			members(player.parse(sources),
				[&](Text key, Value value)
				{
					if (key != "inventory" && key != "inventory_http" && key != "inventory_native")
						player.add(player.doc.root, key, player.copy(value));
				});
		}
		auto bytes = player.doc.encode();
		if (!bytes) return std::unexpected(Fault::invalid);
		page.fields.emplace_back(hud ? "hud" : "full");
		page.rows.front().emplace_back(DatasetPage::Json{std::move(*bytes)});
		return page;
	}

	std::optional<ActiveConfigs> active_configs(Stock const& stock)
	{
		PlayerRows source(stock, "raw");
		auto* root = source.merged().root;
		if (!root) return {};
		source.select_loadouts(root);
		ActiveConfigs result;
		members(field(root, "LoadOutPresets"),
			[&](Text, Value presets)
			{
				elements(presets,
					[&](unsigned, Value preset)
					{
						if (!source.active.contains(identifier(field(preset, "ItemId")))) return;
						members(preset,
							[&](Text, Value slot)
							{
								auto id = identifier(field(slot, "ItemId"));
								auto* config = field(slot, "mod");
								if (!id.empty() && yyjson_mut_is_uint(config) && yyjson_mut_get_uint(config) <= 99)
									result[id].insert(unsigned(yyjson_mut_get_uint(config)));
							});
					});
			});
		return result;
	}

	std::optional<OwnedGear> ordered_gear(Stock const& stock)
	{
		if (!stock.http) return {};
		PlayerRows source(stock, "raw");
		auto* root = source.merged().root;
		constexpr Text keys[]{"Suits", "LongGuns", "Pistols", "Melee"};
		OwnedGear result;
		for (unsigned i = 0; i < result.size(); ++i)
		{
			auto* list = field(root, keys[i]);
			if (!yyjson_mut_is_arr(list)) return {};
			auto it = yyjson_mut_arr_iter_with(list);
			while (auto* item = yyjson_mut_arr_iter_next(&it))
			{
				auto path = text(field(item, "ItemType"));
				if (path.empty()) return {};
				auto* alt = field(item, "mAltWeaponModeId");
				if (!alt) alt = field(item, "AltWeaponModeId");
				if (i && alt && !yyjson_mut_is_null(alt) && !(yyjson_mut_is_str(alt) && text(alt).empty())) continue;
				result[i].emplace_back(path);
			}
		}
		return result;
	}

	std::string_view PlayerNames::resolve(std::string_view id, bool mission) const
	{
		auto key = AssetNames::key(id);
		auto lookup = [&](AssetNamesPin const& source) -> std::string_view
		{
			if (source)
				if (auto it = source->entries.find(key); it != source->entries.end()) return it->second;
			return {};
		};
		if (mission)
		{
			if (auto name = lookup(nodes); !name.empty()) return name;
			if (key == "solnode801") return "Sanctuary Onslaught";
			if (key == "solnode802") return "Elite Sanctuary Onslaught";
			return id;
		}
		auto item = [&]()
		{
			auto name = lookup(official);
			return name.empty() ? lookup(community) : name;
		};
		if (auto name = item(); !name.empty()) return name;
		if (auto at = key.find("/storeitems/"); at != key.npos)
		{
			key.erase(at, std::string_view("/storeitems").size());
			if (auto name = item(); !name.empty()) return name;
		}
		return id;
	}

	Answer player_records(compute::Team& team, ReadDataset const& op, Stock const& stock,
		Projections::Sources const& sources, PlayerNames const& labels)
	{
		if (!stock.profile && !stock.http) return std::unexpected(Fault::busy);
		auto cursor = sources.cursor;
		auto revision = [](AssetNamesPin const& pin) -> std::uint64_t
		{
			return pin ? pin->revision : 0;
		};
		if (revision(labels.nodes) || revision(labels.official) || revision(labels.community))
			cursor.revision = content_revision(std::format("{}:{}:{}:{}", cursor.revision, revision(labels.nodes),
				revision(labels.official), revision(labels.community)));
		query::Scan scan(op, cursor);
		if (auto why = scan.fault()) return std::unexpected(*why);
		PlayerRows projection(stock, scan.view());
		if (!projection.build(team, sources.data ? Text(*sources.data) : Text{}, &scan))
			return std::unexpected(Fault::invalid);
		return query::read_fields(team, op, scan, projection.rows,
			[&](Record const& record, query::Field const& column) { return projection.value(record, column, labels); });
	}
} // namespace retinue::service
