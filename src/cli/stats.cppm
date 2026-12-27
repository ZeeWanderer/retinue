module;
#include <algorithm>
#include <charconv>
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

export module retinue.cli.stats;
import retinue.operations;
import retinue.protocol.warframe.stats_config;
import retinue.result;

namespace retinue::cli
{
	using namespace service;
	export struct StatsOptions
	{
		std::string item, target;
		std::vector<std::string> members, configs, effects;
		bool unmodded{}, bounds{};
		unsigned armor{};
	};

	namespace
	{
		using Role = ReadStats::Role;
		using Item = ReadStats::Item;
		using Selection = ReadStats::Selection;
		using Value = yyjson_val*;

		std::string text(Value v)
		{
			if (!yyjson_is_str(v)) return {};
			std::string result(yyjson_get_str(v), yyjson_get_len(v));
			return result.contains('\0') ? std::string{} : result;
		}
		std::string field(Value row, char const* key)
		{
			return text(yyjson_obj_get(row, key));
		}
		bool number(Value value, std::optional<unsigned>& out, unsigned limit)
		{
			if (!value) return true;
			if (!yyjson_is_uint(value) || yyjson_get_uint(value) > limit) return false;
			out = unsigned(yyjson_get_uint(value));
			return true;
		}

		// Authored files describe visual topology. Translate the resulting order once
		// into the same positions as inventory selections, including sparse builds.
		using Positions = std::map<std::string, unsigned>;
		Positions topology(Value build, Role role)
		{
			Positions order;
			if (auto* custom = yyjson_obj_get(build, "topology"))
			{
				auto regions = yyjson_arr_iter_with(yyjson_obj_get(custom, "regions"));
				while (auto* region = yyjson_arr_iter_next(&regions))
				{
					auto* values = yyjson_obj_get(region, "slots");
					if (!yyjson_is_arr(values)) return {};
					auto slots = yyjson_arr_iter_with(values);
					while (auto* slot = yyjson_arr_iter_next(&slots))
					{
						auto id = field(slot, "id");
						if (id.empty() || !order.emplace(id, order.size()).second) return {};
					}
				}
				return order;
			}
			if (role == Role::frame) order.emplace("aura", 0);
			if (role == Role::melee) order.emplace("stance", 0);
			order.emplace("exilus", order.size());
			for (unsigned i = 1; i <= 8; ++i) order.emplace("mod-" + std::to_string(i), order.size());
			order.emplace("arcane-1", order.size());
			order.emplace("arcane-2", order.size());
			return order;
		}

		std::optional<ReadStats::Loadout> inline_build(Value build, Role role)
		{
			ReadStats::Loadout data;
			data.definition = field(build, "definition_id");
			auto* config = yyjson_obj_get(build, "config");
			auto* values = yyjson_obj_get(config, "upgrade_slots");
			if (data.definition.empty() || !yyjson_is_arr(values) || yyjson_arr_size(values) > 32 ||
				!number(yyjson_obj_get(build, "rank"), data.rank, 30))
				return {};
			if (!data.rank && role == Role::frame && yyjson_get_uint(yyjson_obj_get(build, "xp")) >= 900000)
				data.rank = 30;
			data.evolutions = field(build, "skill_tree");
			auto order = topology(build, role);
			if (order.empty()) return {};
			std::map<unsigned, std::pair<std::string, GearInstance::Upgrade>> mods;
			auto upgrades = yyjson_arr_iter_with(values);
			while (auto* mod = yyjson_arr_iter_next(&upgrades))
			{
				auto pos = order.find(field(mod, "topology_slot"));
				if (pos == order.end()) return {};
				GearInstance::Upgrade value{};
				value.item = field(mod, "item_type");
				if (value.item.empty() || !number(yyjson_obj_get(mod, "rank"), value.rank, 128) ||
					!mods.try_emplace(pos->second, pos->first, std::move(value)).second)
					return {};
			}
			for (auto& [_, entry] : mods)
			{
				auto& [id, value] = entry;
				auto i = unsigned(data.upgrades.size());
				value.slot = i < 8 ? 7 - i : i;
				data.upgrade_slots.emplace(value.slot, std::move(id));
				data.upgrades.push_back(std::move(value));
			}
			std::set<std::string> ids;
			auto* shard_slots = yyjson_obj_get(build, "shard_slots");
			if (shard_slots && !yyjson_is_arr(shard_slots)) return {};
			auto shards = yyjson_arr_iter_with(shard_slots);
			while (auto* shard = yyjson_arr_iter_next(&shards))
			{
				auto id = field(shard, "slot_id");
				auto key = field(yyjson_obj_get(shard, "upgrade"), "UpgradeType");
				if (id.empty() || key.empty() || !ids.insert(id).second) return {};
				data.shards.push_back(std::move(key));
				data.shard_slots.push_back(std::move(id));
			}
			if (!read_abilities(data, build)) return {};
			return data;
		}

		std::optional<Selection> member(Value value)
		{
			if (auto selector = field(value, "item"); !selector.empty())
			{
				Item item{std::move(selector), {}, false};
				auto* mode = yyjson_obj_get(value, "unmodded");
				auto* config = yyjson_obj_get(value, "config");
				if ((mode && !yyjson_is_bool(mode)) || !number(config, item.config, 99) ||
					yyjson_obj_size(value) != 1u + unsigned(mode != nullptr) + unsigned(config != nullptr))
					return {};
				item.unmodded = yyjson_is_true(mode);
				return Selection{Role::automatic, std::move(item)};
			}
			if (yyjson_obj_size(value) != 1) return {};
			auto* build = yyjson_obj_get(value, "build");
			auto type = field(build, "class");
			auto role = type == "warframe"  ? Role::frame :
			            type == "secondary" ? Role::secondary :
			            type == "primary"   ? Role::primary :
			            type == "melee"     ? Role::melee :
			                                  Role::automatic;
			if (role == Role::automatic) return {};
			auto data = inline_build(build, role);
			if (!data) return {};
			return Selection{role, std::move(*data)};
		}

		std::pair<std::string, std::string> assignment(std::string const& arg)
		{
			auto sep = arg.find('=');
			if (sep == arg.npos) return {};
			return {arg.substr(0, sep), arg.substr(sep + 1)};
		}
		std::optional<unsigned> integer(std::string_view input)
		{
			unsigned n{};
			auto end = input.data() + input.size();
			auto [next, ec] = std::from_chars(input.data(), end, n);
			if (ec != std::errc{} || next != end) return {};
			return n;
		}
	} // namespace

	export Result<ReadStats> buildset(StatsOptions const& options, std::optional<std::string_view> file)
	{
		std::map<std::string, Selection> selections;
		if (file)
		{
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(file->data(), file->size(), 0), yyjson_doc_free);
			auto* root = yyjson_doc_get_root(doc.get());
			if (!yyjson_is_obj(root) || yyjson_obj_size(root) > 16)
				return fail(Errc::invalid, "expected a slot-keyed buildset object");
			auto entries = yyjson_obj_iter_with(root);
			while (auto* key = yyjson_obj_iter_next(&entries))
			{
				auto slot = text(key);
				auto choice = member(yyjson_obj_iter_get_val(key));
				if (slot.empty() || !choice) return fail(Errc::invalid, "invalid buildset item or inline topology");
				if (!selections.emplace(slot, std::move(*choice)).second)
					return fail(Errc::invalid, "duplicate buildset slot");
			}
		}
		auto add = [&](std::string const& slot, std::string const& selector)
		{
			return !slot.empty() && !selector.empty() &&
			       selections.emplace(slot, Selection{Role::automatic, Item{selector, {}, false}}).second;
		};
		if (!options.item.empty() && !add(options.target, options.item))
			return fail(Errc::invalid, "duplicate buildset target");
		for (auto& arg : options.members)
		{
			auto [slot, item] = assignment(arg);
			if (!add(slot, item)) return fail(Errc::invalid, "expected a new slot=item for --with");
		}
		auto target = selections.find(options.target);
		if (target == selections.end())
			return fail(Errc::invalid, "missing buildset target; use --target to select a slot");
		if (selections.size() > 16) return fail(Errc::invalid, "at most 16 buildset slots");
		if (options.unmodded)
		{
			auto* item = std::get_if<Item>(&target->second.source);
			if (!item) return fail(Errc::invalid, "--unmodded requires an item");
			item->unmodded = true;
		}
		std::set<std::string> configured;
		for (auto& arg : options.configs)
		{
			auto [slot, value] = assignment(arg);
			auto it = selections.find(slot);
			auto index = integer(value);
			if (!index || *index > 99 || it == selections.end() || !configured.insert(slot).second)
				return fail(Errc::invalid, "expected one config index (0-99) per item slot");
			auto* item = std::get_if<Item>(&it->second.source);
			if (!item) return fail(Errc::invalid, "config requires an item");
			item->config = *index;
		}
		ReadStats request;
		request.bounds = options.bounds;
		request.armor = options.armor;
		std::set<std::string> effects;
		for (auto& arg : options.effects)
		{
			auto [key, value] = assignment(arg);
			auto count = integer(value);
			if (!count || *count > 10000 || key.empty() || !effects.insert(key).second)
				return fail(Errc::invalid, "expected unique effect=stacks");
			request.effects.emplace_back(key, *count);
		}
		for (auto& [slot, selection] : selections)
		{
			if (auto* item = std::get_if<Item>(&selection.source); item && item->unmodded && item->config)
				return fail(Errc::invalid, "an unmodded item cannot select a configuration");
			selection.slot = slot;
		}
		request.selections.push_back(std::move(target->second));
		selections.erase(target);
		for (auto& [_, choice] : selections) request.selections.push_back(std::move(choice));
		return request;
	}
} // namespace retinue::cli
