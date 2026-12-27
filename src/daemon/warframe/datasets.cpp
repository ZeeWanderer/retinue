module;
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <functional>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

module retinue.daemon.warframe.projections;
import retinue.compute;
import retinue.daemon.reads;
import retinue.daemon.query;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.world;

namespace retinue::service
{
	using query::Cell;

	// Plan with the same field usage as the worker, including free terms and sort
	// keys. Raw exports and projections that never use name need no catalog I/O.
	static bool needs_names(ReadDataset const& op)
	{
		query::Scan scan(op, op.expected ? *op.expected : Cursor{});
		if (scan.fault() || scan.view() == "raw") return false;
		auto columns = scan.columns();
		for (unsigned i = 0; i < columns.size(); ++i)
			if (columns[i].name == "name") return scan.needed(i, false) || (op.limit && scan.needed(i, true));
		return false;
	}

	void query_player(Reads& reads, std::uint64_t id, ReadDataset op, Projections const& player, RecipeSource& recipes,
		std::uint64_t epoch, World const& world, PublicExports& exports, ItemSource& items)
	{
		compute::Graph graph;
		if (op.dataset == "recipes" || op.dataset == "ingredients")
		{
			auto output = graph.produce(
				[op = std::move(op), epoch](compute::Team& team, Catalog const& source) -> Answer
				{
					Cursor mark{epoch, source->revision};
					if (op.dataset == "recipes")
					{
						auto rows = std::views::zip(source->items, source->details);
						return query::read(team, op, mark, rows,
							[](auto record)
							{
								auto const& [row, fields] = record;
								auto cell = [](auto const& value)
								{
									return value ? Cell(*value) : Cell();
								};
								return std::array<Cell, 10>{row.id, row.result, std::uint64_t(row.parts.size()),
									cell(fields.build_time), cell(fields.build_price),
									cell(fields.skip_build_time_price), cell(fields.result_count),
									cell(fields.consume_on_use), fields.ingredients_count,
									cell(fields.secret_ingredients_count)};
							});
					}
					struct Part
					{
						Recipes::Recipe const* recipe;
						Recipes::Ingredient const* ingredient;
					};
					std::vector<Part> edges;
					for (auto& row : source->items)
					{
						if (edges.size() + row.parts.size() > 500000) return std::unexpected(Fault::provider);
						for (auto& part : row.parts) edges.emplace_back(&row, &part);
					}
					return query::read(team, op, mark, edges,
						[&](Part part)
						{
							return std::array<Cell, 4>{part.recipe->id, part.recipe->result,
								source->materials[part.ingredient->index], std::uint64_t(part.ingredient->required)};
						});
				},
				recipes.acquire(graph));
			return reads.submit(id, std::move(graph), output);
		}
		auto stock = player.inventory();
		auto current = [stock, &player]
		{
			return player.inventory() == stock;
		};
		if (stock && op.dataset == "player")
		{
			auto labels = needs_names(op);
			auto output = graph.produce(
				[op = std::move(op), stock, sources = player.sources()](compute::Team& team, AssetNamesPin const& nodes,
					AssetNamesPin const& official, AssetNamesPin const& community)
				{ return player_records(team, op, *stock, sources, {nodes, official, community}); },
				labels ? world.cached_nodes(graph) : graph.input(AssetNamesPin{}),
				labels ? exports.cached_names(graph) : graph.input(AssetNamesPin{}),
				labels ? items.cached_names(graph) : graph.input(AssetNamesPin{}));
			return reads.submit(id, std::move(graph), output, current);
		}
		auto output = graph.produce(
			[op = std::move(op), stock, failed = player.storage_failed()](compute::Team& team) -> Answer
			{
				if (!stock) return std::unexpected(failed ? Fault::storage : Fault::busy);
				if (op.dataset != "inventory" && op.dataset != "equipment") return std::unexpected(Fault::invalid);
				if (op.dataset == "inventory")
					return query::read(team, op, stock->cursor, stock->counts,
						[](auto& row) { return std::array<Cell, 2>{row.first, row.second}; });
				if (!stock->equipment) return std::unexpected(Fault::busy);
				return query::read(team, op, stock->cursor, *stock->equipment,
					[](auto& row)
					{
						auto& facts = row.second;
						return std::array<Cell, 4>{row.first, std::uint64_t(facts.owned), facts.xp, facts.subsumed};
					});
			});
		reads.submit(id, std::move(graph), output, current);
	}
} // namespace retinue::service
