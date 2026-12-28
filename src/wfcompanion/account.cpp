module;
#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.wf.inventory;

namespace retinue::wf
{
	namespace
	{
		using Json = yyjson_val*;
		using Gear = service::GearInstance;
		struct Installed
		{
			std::string_view path;
			std::optional<unsigned> rank;
		};
		using Mods = std::map<std::string_view, Installed>;

		std::string_view str(Json value)
		{
			if (!yyjson_is_str(value)) return {};
			auto text = std::string_view(yyjson_get_str(value), yyjson_get_len(value));
			return text.contains('\0') ? std::string_view{} : text;
		}
		std::string_view field(Json row, char const* key)
		{
			return str(yyjson_obj_get(row, key));
		}
		std::string_view id(Json value)
		{
			return yyjson_is_obj(value) ? field(value, "$oid") : str(value);
		}
		std::optional<std::uint64_t> count(Json row, char const* key)
		{
			auto* value = yyjson_obj_get(row, key);
			if (yyjson_is_uint(value)) return yyjson_get_uint(value);
			return {};
		}

		std::optional<unsigned> rank(Json mod)
		{
			if (auto level = count(yyjson_obj_get(mod, "UpgradeFingerprint"), "lvl"); level && *level <= 128)
				return unsigned(*level);
			auto bytes = field(mod, "UpgradeFingerprint");
			if (bytes.empty() || bytes.size() > 4096) return {};
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
			auto level = count(yyjson_doc_get_root(doc.get()), "lvl");
			if (level && *level <= 128) return unsigned(*level);
			return {};
		}

		void read_upgrades(Account& account, Json raw, Mods& mods)
		{
			auto* stacks = yyjson_obj_get(raw, "RawUpgrades");
			auto* copies = yyjson_obj_get(raw, "Upgrades");
			if (yyjson_arr_size(copies) > 65536 || yyjson_arr_size(stacks) > 65536) return;
			bool complete = yyjson_is_arr(stacks) && yyjson_is_arr(copies);
			using Key = std::pair<std::string_view, std::optional<unsigned>>;
			std::map<Key, std::uint64_t> totals;
			auto add = [&](std::string_view path, std::optional<unsigned> level, std::uint64_t amount)
			{
				if (path.empty() || path.size() > 1024) return false;
				if (!amount) return true;
				auto& sum = totals[{path, level}];
				if (amount > std::numeric_limits<std::uint64_t>::max() - sum) return false;
				sum += amount;
				return totals.size() <= 32768;
			};
			auto entries = yyjson_arr_iter_with(copies);
			while (auto* row = yyjson_arr_iter_next(&entries))
			{
				Installed mod{field(row, "ItemType"), rank(row)};
				if (auto key = id(yyjson_obj_get(row, "ItemId")); !key.empty())
				{
					auto [it, unique] = mods.emplace(key, mod);
					if (!unique)
					{
						it->second = {};
						complete = false;
					}
				}
				if (complete) complete = add(mod.path, mod.rank, 1);
			}
			if (!complete) return;
			auto groups = yyjson_arr_iter_with(stacks);
			while (auto* row = yyjson_arr_iter_next(&groups))
			{
				auto amount = count(row, "ItemCount");
				if (!amount || !add(field(row, "ItemType"), 0, *amount)) return;
			}
			auto& result = account.upgrades.emplace();
			result.reserve(totals.size());
			for (auto& [key, total] : totals) result.emplace_back(std::string(key.first), key.second, total);
		}

		bool configuration(Gear::Config& row, Json src, Mods const& mods)
		{
			// Some special weapons encode an empty config as [] instead of {}.
			// It still owns its slot. A populated array has no known config schema.
			if (yyjson_is_arr(src)) return yyjson_arr_size(src) == 0;
			if (!yyjson_is_obj(src)) return false;
			row.name = field(src, "Name");
			auto slots = yyjson_arr_iter_with(yyjson_obj_get(src, "Upgrades"));
			while (auto* entry = yyjson_arr_iter_next(&slots))
			{
				auto key = id(entry);
				if (key.empty()) continue;
				auto& slot = row.upgrades.emplace_back();
				slot.slot = unsigned(slots.idx - 1);
				if (key.starts_with('/'))
				{
					slot.item = key;
					slot.rank = 0;
				}
				else
				{
					slot.instance = key;
					if (auto it = mods.find(key); it != mods.end())
					{
						slot.item = it->second.path;
						slot.rank = it->second.rank;
					}
				}
			}
			auto* overrides = yyjson_obj_get(src, "AbilityOverride");
			if (yyjson_is_obj(overrides))
			{
				auto ability = field(overrides, "Ability");
				auto index = count(overrides, "Index");
				if (ability.empty() || !index || *index >= 4) return false;
				row.abilities.emplace_back(ability);
				row.replaced_slot = unsigned(*index);
				return true;
			}
			auto abilities = yyjson_arr_iter_with(overrides);
			while (auto* value = yyjson_arr_iter_next(&abilities)) row.abilities.emplace_back(str(value));
			return true;
		}

		bool instance(
			Account& account, Json row, char const* category, Mods const& mods, std::set<std::string_view>& seen)
		{
			auto key = id(yyjson_obj_get(row, "ItemId"));
			if (key.empty()) return !yyjson_obj_get(row, "Configs");
			if (account.gear.size() >= 8192 || !seen.insert(key).second) return false;
			auto& gear = account.gear.emplace_back();
			gear.id = key;
			gear.item = field(row, "ItemType");
			gear.collection = category;
			gear.name = field(row, "ItemName");
			gear.xp = count(row, "XP").value_or(0);
			gear.forma = unsigned(count(row, "Polarized").value_or(0));
			gear.features = unsigned(count(row, "Features").value_or(0));
			gear.evolutions = field(row, "SkillTree");
			auto overrides = yyjson_arr_iter_with(yyjson_obj_get(row, "Polarity"));
			while (auto* p = yyjson_arr_iter_next(&overrides))
			{
				auto index = count(p, "Slot");
				if (!index || *index >= 64) return false;
				gear.overrides.emplace_back(unsigned(*index), std::string(field(p, "Value")));
			}
			auto* configs = yyjson_obj_get(row, "Configs");
			if (configs && !yyjson_is_null(configs) && (!yyjson_is_arr(configs) || yyjson_arr_size(configs) > 32))
				return false;
			auto rows = yyjson_arr_iter_with(configs);
			while (auto* config = yyjson_arr_iter_next(&rows))
			{
				if (yyjson_is_null(config)) continue;
				auto& target = gear.configs.emplace_back();
				target.index = unsigned(rows.idx - 1);
				if (!configuration(target, config, mods)) return false;
			}
			auto shards = yyjson_arr_iter_with(yyjson_obj_get(row, "ArchonCrystalUpgrades"));
			while (auto* shard = yyjson_arr_iter_next(&shards)) gear.shards.emplace_back(field(shard, "UpgradeType"));
			auto bytes = service::instance_bytes(gear);
			if (!bytes || bytes > service::max_frame - 64) return false;
			account.sizes.push_back(bytes);
			return true;
		}

		service::PlayerProfile player_profile(Json raw, std::string_view player)
		{
			service::PlayerProfile p;
			if (player.size() <= 256 && !player.contains('\0')) p.name = player;
			auto region = field(raw, "LastRegionPlayed");
			if (region.size() <= 512) p.region = region;
			if (auto level = count(raw, "PlayerLevel"); level && *level <= 256) p.level = unsigned(*level);
			p.credits = count(raw, "RegularCredits");
			p.platinum = count(raw, "PremiumCredits");
			p.personal_platinum = count(raw, "PremiumCreditsFree");
			p.trades = count(raw, "TradesRemaining");
			p.focus = count(raw, "DailyFocus");
			p.endo = count(raw, "FusionPoints");
			auto jobs = yyjson_arr_iter_with(yyjson_obj_get(raw, "PendingRecipes"));
			while (auto* job = yyjson_arr_iter_next(&jobs)) p.pending.emplace_back(field(job, "ItemType"));
			return p;
		}
	} // namespace

	std::shared_ptr<Account const> extract_account(Json raw, std::string_view player)
	{
		auto out = std::make_shared<Account>();
		out->profile = player_profile(raw, player);
		Mods mods;
		read_upgrades(*out, raw, mods);
		std::set<std::string_view> seen;
		bool valid = true, observed = false;
		auto collect = [&](Json array, char const* category, bool consumed = false)
		{
			if (!array) return true;
			if (!yyjson_is_arr(array) || yyjson_arr_size(array) > 32768) return false;
			if (category) observed = true;
			auto rows = yyjson_arr_iter_with(array);
			while (auto* row = yyjson_arr_iter_next(&rows))
			{
				auto path = field(row, consumed ? "s" : "ItemType");
				auto xp = count(row, "XP");
				if (path.empty() || path.size() > 1024 ||
					(!xp && (yyjson_obj_get(row, "XP") || (!category && !consumed))))
					return false;
				auto& facts = out->equipment[std::string(path)];
				if (xp) facts.xp = std::max(facts.xp, *xp);
				if (consumed) facts.subsumed = true;
				if (!category) continue;
				++facts.owned;
				facts.incarnon |= bool(count(row, "Features").value_or(0) & 512) || !field(row, "SkillTree").empty();
				facts.shards |= yyjson_arr_size(yyjson_obj_get(row, "ArchonCrystalUpgrades")) != 0;
				if (valid) valid = instance(*out, row, category, mods, seen);
			}
			return out->equipment.size() <= 32768;
		};
		// Losing an equipment projection must not discard the source observation.
		auto without_gear = [&]
		{
			out->equipment.clear();
			out->gear.clear();
			out->sizes.clear();
			out->gear_status = GearStatus::invalid_collection;
			return out;
		};
		for (auto key : {"Suits", "LongGuns", "Pistols", "Melee", "Sentinels", "SentinelWeapons", "SpaceSuits",
				 "SpaceGuns", "SpaceMelee", "MechSuits", "Hoverboards", "Robotics", "KubrowPets", "MoaPets",
				 "OperatorAmps", "DataKnives", "SpecialItems"})
			if (!collect(yyjson_obj_get(raw, key), key)) return without_gear();
		auto* foundry = yyjson_obj_get(raw, "InfestedFoundry");
		if (!collect(yyjson_obj_get(raw, "XPInfo"), nullptr) || (foundry && !yyjson_is_obj(foundry)) ||
			!collect(yyjson_obj_get(foundry, "ConsumedSuits"), nullptr, true))
			return without_gear();
		// One malformed instance must not publish a partial planner inventory.
		if (observed) out->gear_status = valid ? GearStatus::complete : GearStatus::invalid_instance;
		if (!valid)
		{
			out->gear.clear();
			out->sizes.clear();
		}
		return out;
	}
} // namespace retinue::wf
