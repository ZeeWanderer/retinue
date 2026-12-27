module;
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.service;
import retinue.compute;
import retinue.daemon.files;
import retinue.daemon.products;
import retinue.daemon.query;
import retinue.daemon.reads;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.world_data_p;

namespace retinue::service
{
	namespace
	{
		using Text = std::string_view;
		using Paths = std::vector<Text>;
		using query::Cell;
		using namespace std::string_view_literals;
		using namespace world_data;

		// The game starts an independent Luau sequence for each category. The
		// seed is a signed 32-bit sum, widened before initializing PCG32.
		struct Draws
		{
			std::uint64_t state;

			explicit Draws(std::int32_t seed) : state(std::uint64_t(seed) + 105)
			{
				next();
			}

			std::uint32_t next()
			{
				auto old = state;
				state = old * 6364136223846793005ULL + 105;
				return std::rotr(std::uint32_t(((old >> 18) ^ old) >> 27), int(old >> 59));
			}

			Text take(Paths& paths)
			{
				auto at = (std::uint64_t(next()) * paths.size()) >> 32;
				auto path = paths[at];
				paths.erase(paths.begin() + at);
				return path;
			}
		};

		struct Eligibility
		{
			std::set<Text> allowed;
			std::map<Text, Text> aliases;

			Eligibility(std::vector<std::string> const& items, std::vector<EquipmentPools::Alias> const& mapping)
				: allowed(items.begin(), items.end())
			{
				for (auto& entry : mapping) aliases.insert_or_assign(entry.source, entry.canonical);
			}

			Text canonical(Text path) const
			{
				std::set<Text> visited;
				while (visited.insert(path).second)
				{
					auto it = aliases.find(path);
					if (it == aliases.end() || it->second == path) break;
					path = it->second;
				}
				return path;
			}

			Paths owned(std::vector<std::string> const& inventory, bool weapons) const
			{
				Paths values;
				std::set<Text> seen;
				for (auto& item : inventory)
				{
					if (!allowed.contains(item)) continue;
					auto path = canonical(item);
					if (weapons && (path == "/Lotus/Weapons/Tenno/Shotgun/QuadShotgunBase" ||
									   path == "/Lotus/Weapons/Tenno/Melee/Dagger/DarkDaggerBase"))
						path = canonical(path.substr(0, path.size() - 4));
					if (seen.insert(path).second) values.push_back(path);
				}
				return values;
			}
		};

		struct Category
		{
			char const* key;
			char const* alternate;
			std::vector<std::string> const& catalog;
			Paths owned;
		};

		struct Choice
		{
			std::string id;
			Text type, status, category, item, name, source;
			std::optional<bool> owned;
			std::optional<std::int32_t> seed;
			std::uint64_t start{}, end{};
		};

		bool select(std::vector<Choice>& rows, Choice const& base, Category const& category, yyjson_val* forced,
			ItemPin const& labels)
		{
			auto* list = yyjson_obj_get(forced, category.key);
			if (!list) list = yyjson_obj_get(forced, category.alternate);
			if (list && (!yyjson_is_arr(list) || yyjson_arr_size(list) > 3)) return false;
			Paths fixed;
			auto it = yyjson_arr_iter_with(list);
			while (auto* entry = yyjson_arr_iter_next(&it))
			{
				auto path = text(entry);
				for (auto key : {"ItemType", "itemType", "type"})
					if (path.empty()) path = field(entry, key);
				if (path.empty()) return false;
				fixed.push_back(path);
			}

			Draws draw(*base.seed);
			Paths picked;
			auto emit = [&](Text path, Text source)
			{
				auto& row = rows.emplace_back(base);
				row.id = std::format("{}:{}:{}", base.id, category.key, picked.size());
				row.category = category.key;
				row.item = path;
				row.name = path.substr(path.rfind('/') + 1);
				if (labels)
					if (auto match = labels->definitions.find(path); match != labels->definitions.end())
						row.name = match->second->name;
				row.source = source;
				row.owned = std::ranges::contains(category.owned, path);
				picked.push_back(path);
			};
			auto owned = category.owned;
			if (fixed.size() < 3 && !owned.empty()) emit(draw.take(owned), "owned");
			Paths pool(category.catalog.begin(), category.catalog.end());
			// Drawing a duplicate consumes the roll and removes its pool entry.
			for (auto count = fixed.size(); count < 2 && !pool.empty();)
			{
				auto path = draw.take(pool);
				if (std::ranges::contains(picked, path)) continue;
				emit(path, "catalog");
				++count;
			}
			for (auto path : fixed) emit(path, "forced");
			return true;
		}

		struct Inputs
		{
			std::optional<OwnedGear> owned;
			std::optional<std::uint32_t> seed;
			std::string build;
			std::uint64_t revision{};
			bool offline{};
		};

		Inputs inputs(std::shared_ptr<Stock const> const& stock, Projections::Sources const& sources,
			std::optional<Rotation> const& current)
		{
			Inputs result;
			if (!stock) return result;
			result.offline = stock->offline;
			result.revision = stock->cursor.revision;
			if (result.offline && sources.data)
			{
				auto doc = parse(*sources.data);
				auto* account = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "account");
				auto* seed = yyjson_obj_get(account, "archimedea_seed");
				if (yyjson_is_uint(seed) && yyjson_get_uint(seed) <= UINT32_MAX)
					result.seed = std::uint32_t(yyjson_get_uint(seed));
				result.build = field(account, "equipment_build");
			}
			else if (!result.offline && current)
			{
				result.seed = current->seed;
				result.build = current->build;
			}
			if (result.seed) result.owned = ordered_gear(*stock);
			return result;
		}

		World::Loadout summarize(Choice const& base, Text warning, bool offline, std::span<Choice const> choices)
		{
			World::Loadout result{base.status, warning, base.seed, offline, {}};
			for (auto& row : choices)
			{
				auto& group = result.choices[row.category];
				if (!group.empty()) group += ", ";
				group += row.name;
				if (row.owned.value_or(false)) group += " [owned]";
			}
			for (auto key : {"suits", "primaries", "secondaries", "melees"})
			{
				auto group = result.choices.find(key);
				if (group == result.choices.end()) continue;
				auto& all = result.choices["loadouts"];
				if (!all.empty()) all += " | ";
				all += std::format("{}: {}", key, group->second);
			}
			return result;
		}

		Answer loadout_rows(compute::Team& team, ReadDataset const& op, World::Document const& document,
			Inputs const& context, std::optional<EquipmentPools> const& pools, ItemPin const& labels)
		{
			Text warning;
			Text status = "ready";
			if (!context.revision) status = "missing_inventory";
			else if (!context.seed) status = "missing_account_seed";
			else if (!context.owned) status = "incomplete_inventory";
			else if (!pools) status = "missing_equipment_pools";
			else if (context.build.empty() || context.build != pools->build)
			{
				if (context.offline) warning = "unverified_game_metadata";
				else status = "equipment_build_mismatch";
			}
			Text build = pools ? Text(pools->build) : Text{};
			auto cursor = document.edition.cursor;
			cursor.revision = content_revision(
				std::format("{}:{}:{}:{}:{}:{}:{}:{}", cursor.revision, context.revision, context.seed.value_or(0),
					context.build, build, status, context.offline, labels ? labels->revision : 0));
			query::Scan scan(op, cursor);
			if (auto why = scan.fault()) return std::unexpected(*why);
			auto doc = parse(*document.bytes);
			auto* list = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "Conquests");
			if (!yyjson_is_arr(list) || yyjson_arr_size(list) > 32) return std::unexpected(Fault::provider);
			std::vector<Category> categories;
			if (status == "ready")
			{
				Eligibility suits(pools->owned_suits, pools->suit_aliases);
				Eligibility weapons(pools->owned_weapons, pools->weapon_aliases);
				auto& items = *context.owned;
				categories.emplace_back("suits", "Suits", pools->suits, suits.owned(items[0], false));
				categories.emplace_back("primaries", "Primaries", pools->primaries, weapons.owned(items[1], true));
				categories.emplace_back(
					"secondaries", "Secondaries", pools->secondaries, weapons.owned(items[2], true));
				categories.emplace_back("melees", "Melees", pools->melees, weapons.owned(items[3], true));
			}
			std::vector<Choice> rows;
			std::vector<World::Loadout> weeks;
			auto it = yyjson_arr_iter_with(list);
			while (auto* week = yyjson_arr_iter_next(&it))
			{
				if (team.cancelled()) return std::unexpected(Fault::expired);
				Choice base{};
				base.type = field(week, "Type");
				if (base.type.empty()) return std::unexpected(Fault::provider);
				base.start = timestamp(week, "Activation");
				base.end = timestamp(week, "Expiry");
				base.id = std::format("{}:{}", base.type, base.start);
				auto* seed = yyjson_obj_get(week, "RandomSeed");
				base.status = status;
				if (status == "ready" && !yyjson_is_int(seed)) base.status = "missing_worldstate_seed";
				if (base.status != "ready")
				{
					if (document.labels) weeks.push_back(summarize(base, warning, context.offline, {}));
					rows.push_back(base);
					continue;
				}
				base.seed = std::int32_t(std::uint32_t(yyjson_get_sint(seed)) + *context.seed);
				auto* forced = yyjson_obj_get(week, "ForcedLoadouts");
				if (!forced) forced = yyjson_obj_get(week, "forcedLoadout");
				if (forced && !yyjson_is_obj(forced)) return std::unexpected(Fault::provider);
				auto first = rows.size();
				for (auto& category : categories)
					if (!select(rows, base, category, forced, labels)) return std::unexpected(Fault::provider);
				if (document.labels)
					weeks.push_back(summarize(base, warning, context.offline, std::span(rows).subspan(first)));
			}
			if (document.labels) return document.challenges(team, op, scan, yyjson_doc_get_root(doc.get()), weeks);
			return query::read(team, op, scan, rows,
				[&](Choice const& row)
				{
					auto optional = [](Text s)
					{
						return s.empty() ? Cell{} : Cell(s);
					};
					return std::array<Cell, 14>{row.id, row.type, row.status, optional(row.category),
						optional(row.name), optional(row.item), optional(row.source),
						row.owned ? Cell(*row.owned) : Cell{}, row.seed ? Cell(std::int64_t(*row.seed)) : Cell{},
						context.offline, optional(warning), optional(build), row.start ? Cell(row.start) : Cell{},
						row.end ? Cell(row.end) : Cell{}};
				});
		}
	} // namespace

	void Warframe::loadouts(Ticket id, ReadDataset op, compute::Graph graph, compute::Product<World::Document> document)
	{
		auto stock = player_.inventory();
		auto sources = player_.sources();
		auto inventory = graph.produce(
			[stock, sources, current = rotation_](compute::Team&) { return inputs(stock, sources, current); });
		auto metadata = graph.blocking(
			[path = pools_](std::stop_token) { return inspect_pool_cache(read_regular(path, max_request)); });
		auto names = stock && !op.snapshot ? items_.names(graph) : graph.input(ItemPin{});
		auto page = graph.produce(
			[op = std::move(op)](compute::Team& team, Inputs const& context, std::optional<EquipmentPools> const& pools,
				ItemPin const& labels, World::Document const& input)
			{ return input.edition.stamp(loadout_rows(team, op, input, context, pools, labels)); },
			inventory, metadata, names, document);
		reads_.submit(id, std::move(graph), page, current_loadout());
	}
} // namespace retinue::service
