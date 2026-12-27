module;
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.protocol.warframe.stats_config;
import retinue.protocol.warframe.stats;

namespace retinue::service
{
	// A saved player snapshot and an inline build share the same ability configuration.
	export bool read_abilities(ReadStats::Loadout& out, yyjson_val* build)
	{
		auto name = [](yyjson_val* value) -> std::string
		{
			if (!yyjson_is_str(value) || yyjson_get_len(value) > 1024) return {};
			std::string id(yyjson_get_str(value), yyjson_get_len(value));
			return id.contains('\0') ? std::string{} : id;
		};
		auto* config = yyjson_obj_get(build, "config");
		auto* overrides = yyjson_obj_get(config, "ability_override");
		if (yyjson_is_obj(overrides))
		{
			auto id = name(yyjson_obj_get(overrides, "Ability"));
			auto* index = yyjson_obj_get(overrides, "Index");
			if (id.empty() || (index && (!yyjson_is_uint(index) || yyjson_get_uint(index) >= 4))) return false;
			if (index) out.replaced_slot = unsigned(yyjson_get_uint(index));
			out.abilities.push_back(std::move(id));
		}
		else if (overrides && !yyjson_is_null(overrides))
		{
			if (!yyjson_is_arr(overrides) || yyjson_arr_size(overrides) > 4) return false;
			auto values = yyjson_arr_iter_with(overrides);
			while (auto* item = yyjson_arr_iter_next(&values))
			{
				auto id = name(item);
				if (id.empty()) return false;
				out.abilities.push_back(std::move(id));
			}
		}
		auto* ranks = yyjson_obj_get(config, "ability_ranks");
		if (!ranks) ranks = yyjson_obj_get(build, "ability_ranks");
		if (!ranks) return true;
		if (!yyjson_is_obj(ranks) || yyjson_obj_size(ranks) > 5) return false;
		auto values = yyjson_obj_iter_with(ranks);
		while (auto* key = yyjson_obj_iter_next(&values))
		{
			auto id = name(key);
			auto* rank = yyjson_obj_iter_get_val(key);
			if (id.empty() || !yyjson_is_uint(rank) || yyjson_get_uint(rank) > 3 ||
				!out.ability_ranks.emplace(std::move(id), unsigned(yyjson_get_uint(rank))).second)
				return false;
		}
		return true;
	}
} // namespace retinue::service
