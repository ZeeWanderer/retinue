module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>

module retinue.daemon.warframe.collection;
import retinue.compute;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.query;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;
import retinue.operations;

namespace retinue::service
{
	namespace
	{
		using Snapshot = std::shared_ptr<Arsenal const>;
		using Inventory = std::shared_ptr<Stock const>;

		Result<Snapshot> join(compute::Team& team, Cursor cursor, Inventory const& stock, ItemIndex const& catalog,
			RecipeTable const& recipes)
		{
			auto page = std::make_shared<Arsenal>();
			page->cursor = cursor;
			page->version = catalog.version;
			page->observed = bool(stock);
			page->equipment_observed = stock && stock->equipment;
			if (stock && stock->offline) page->offline_at_ms = stock->observed_at_ms;
			if (stock && stock->upgrades) page->upgrades = stock->upgrades->cursor;
			if (stock && stock->instances) page->instances = stock->instances->cursor;
			if (stock && stock->profile) page->profile = *stock->profile;

			auto definition = [&](std::string_view id) -> Definition const*
			{
				auto it = catalog.definitions.find(id);
				return it != catalog.definitions.end() ? it->second : nullptr;
			};
			auto owned = [&](std::string_view id) -> std::uint64_t
			{
				if (!stock) return 0;
				auto it = stock->counts.find(id);
				return it != stock->counts.end() ? it->second : 0;
			};
			std::set<std::string_view, std::less<>> pending;
			if (page->profile)
				for (auto& id : page->profile->pending)
				{
					auto it = recipes.outputs.find(id);
					if (it != recipes.outputs.end()) pending.insert(it->second);
				}
			for (auto& [id, entry] : catalog.definitions)
			{
				if (team.cancelled()) return fail(Errc::cancelled, "collection changed");
				if (!entry->masterable) continue;
				auto& row = page->items.emplace_back();
				row.id = id;
				row.name = entry->name;
				row.category = entry->category;
				row.type = entry->type;
				row.image = entry->image;
				row.prime = entry->prime;
				row.vaulted = entry->vaulted;
				row.mastery = entry->mastery;
				row.rank_limit = entry->ranks;
				row.mastery_per_rank = entry->mastery_per_rank();
				row.pending = pending.contains(id);
				row.ingredient = recipes.ingredients.contains(id);
				if (page->equipment_observed)
				{
					auto it = stock->equipment->find(id);
					if (it != stock->equipment->end())
					{
						auto& evidence = it->second;
						row.owned = evidence.owned;
						row.rank = std::min(
							row.rank_limit, unsigned(std::sqrt(double(evidence.xp) / (5 * row.mastery_per_rank))));
						row.subsumed = evidence.subsumed;
						row.incarnon = evidence.incarnon;
						row.shards = evidence.shards;
					}
				}
				// Allocate within this recipe, never across the alternative builds on
				// the page. The stack total is still needed by the inventory query.
				std::map<std::string_view, std::uint64_t> required;
				double estimate = 1;
				bool missing = false;
				for (auto& part : entry->parts)
				{
					auto& component = row.components.emplace_back();
					component.id = part.item;
					component.required = part.required;
					component.owned = stock ? stock->ingredient_count(part.item) : 0;
					auto& previous = required[part.item];
					if (component.owned > previous)
						component.allocated =
							unsigned(std::min<std::uint64_t>(component.owned - previous, part.required));
					previous += part.required;
					// Some releases list a drop on both the built part and its
					// blueprint. A single owned refinement is still only one roll.
					std::map<std::string_view, double> chances;
					auto include = [&](Definition const& source)
					{
						component.tradable |= source.tradable;
						for (auto& drop : source.drops)
						{
							component.relic_drop = true;
							if (stock && owned(drop.relic))
							{
								auto& best = chances[drop.relic];
								best = std::max(best, drop.probability);
							}
						}
					};
					if (auto* def = definition(part.item))
					{
						component.name = def->reward.empty() ? entry->component_name(*def) : def->reward;
						component.image = def->image;
						component.slug = def->slug;
						include(*def);
					}
					if (component.name.empty()) component.name = part.name;
					if (component.image.empty()) component.image = part.image;
					if (component.slug.empty()) component.slug = part.slug;
					auto [first, end] = recipes.blueprints.equal_range(part.item);
					std::string_view candidate;
					bool ambiguous = false;
					for (auto it = first; it != end; ++it)
					{
						component.recipes.emplace_back(it->second);
						auto quantity = owned(it->second);
						if (quantity > std::numeric_limits<std::uint64_t>::max() - component.blueprints)
							return fail(Errc::invalid, "blueprint count overflow");
						component.blueprints += quantity;
						auto* bp = definition(it->second);
						if (!bp) continue;
						include(*bp);
						if (bp->slug.empty()) continue;
						if (!candidate.empty() && candidate != bp->slug) ambiguous = true;
						candidate = bp->slug;
					}
					if (component.slug.empty() && !ambiguous) component.slug = candidate;
					if (!component.slug.empty()) component.tradable = true;
					double miss = 1;
					for (auto [relic, chance] : chances) miss *= std::pow(1 - chance, owned(relic));
					component.relic_probability = 1 - miss;
					if (component.allocated < component.required)
					{
						estimate *= component.relic_probability;
						missing = true;
					}
				}
				if (missing) row.relic_probability = estimate;
				if (stock && !required.empty())
				{
					row.complete_sets = std::numeric_limits<std::uint64_t>::max();
					for (auto [item, count] : required)
						row.complete_sets = std::min(row.complete_sets, stock->ingredient_count(item) / count);
				}
			}
			if (stock)
				for (auto& [id, quantity] : stock->counts)
				{
					if (!quantity) continue;
					auto& stack = page->stacks.emplace_back();
					stack.id = id;
					stack.owned = quantity;
					if (auto* def = definition(id))
					{
						stack.name = def->name;
						stack.category = def->category;
						stack.image = def->image;
						stack.slug = def->slug;
					}
					auto recipe = recipes.outputs.find(id);
					if (recipe == recipes.outputs.end()) continue;
					if (auto* output = definition(recipe->second))
					{
						if (stack.name.empty() || stack.name == "Blueprint") stack.name = output->name + " Blueprint";
						if (stack.category.empty()) stack.category = output->category;
						if (stack.image.empty()) stack.image = output->image;
					}
				}
			return page;
		}

		Answer scan(compute::Team& team, ReadDataset const& op, Arsenal const& page)
		{
			using query::Cell;
			if (op.dataset == "components")
			{
				struct Edge
				{
					Arsenal::Item const* item;
					Arsenal::Component const* component;
				};
				std::vector<Edge> edges;
				for (auto& item : page.items)
					for (auto& part : item.components) edges.emplace_back(&item, &part);
				return query::read(team, op, page.cursor, edges,
					[&](Edge const& edge)
					{
						auto& c = *edge.component;
						return std::array<Cell, 6>{edge.item->name, c.id, c.name, std::uint64_t(c.required),
							page.observed ? Cell(c.owned) : Cell(), page.observed ? Cell(c.blueprints) : Cell()};
					});
			}
			if (op.dataset == "mastery" && !page.equipment_observed) return std::unexpected(Fault::busy);
			return query::read(team, op, page.cursor, page.items,
				[&](Arsenal::Item const& row)
				{
					auto fact = [&](Cell value)
					{
						return page.equipment_observed ? value : Cell();
					};
					return std::array<Cell, 14>{row.id, row.name, row.category, row.type, row.prime,
						row.vaulted ? Cell(*row.vaulted) : Cell(), fact(std::uint64_t(row.owned)),
						fact(std::uint64_t(row.rank)), std::uint64_t(row.rank_limit), fact(row.rank >= row.rank_limit),
						fact(row.subsumed), page.profile ? Cell(row.pending) : Cell(), fact(row.incarnon),
						fact(row.shards)};
				});
		}
	} // namespace

	struct Collection::State
	{
		using Ticket = std::uint64_t;
		uv_loop_t& loop;
		Jobs& jobs;
		Reads& reads;
		Projections const& player;
		ItemSource& items;
		RecipeSource& recipes;
		Cursor cursor;
		PublishPage publish;
		Snapshot page;
		Payload encoded;
		std::map<Ticket, Cursor> watches;
		std::map<Ticket, ReadDataset> queries;
		std::optional<compute::Submission> running;
		std::uint64_t last{}, refresh{}, generation{};
		using Inputs = std::pair<std::uint64_t, std::uint64_t>;
		Inputs published{};
		bool stopped{};

		State(uv_loop_t& l, Jobs& j, Reads& r, Projections const& p, ItemSource& source, RecipeSource& rec,
			std::uint64_t epoch, PublishPage send)
			: loop(l), jobs(j), reads(r), player(p), items(source), recipes(rec), cursor{epoch, 1},
			  publish(std::move(send))
		{
		}

		void reject(Fault error)
		{
			for (auto& [id, _] : std::exchange(watches, {})) publish(id, std::unexpected(error));
			for (auto& [id, _] : std::exchange(queries, {})) publish(id, std::unexpected(error));
		}
		void evict()
		{
			++generation;
			page.reset();
			encoded.reset();
			if (running) running->stop.request_stop();
		}
		void pump()
		{
			if (stopped || running || (watches.empty() && queries.empty())) return;
			last = uv_now(&loop);
			if (player.restoring()) return;
			auto stock = player.inventory();
			if (page)
			{
				for (auto& [id, op] : std::exchange(queries, {}))
				{
					compute::Graph graph;
					auto rows = graph.produce(
						[op = std::move(op), value = page](compute::Team& team) { return scan(team, op, *value); });
					reads.submit(id, std::move(graph), rows, [this, stock] { return player.inventory() == stock; });
				}
				if (encoded)
				{
					for (auto it = watches.begin(); it != watches.end();)
					{
						if (it->second == cursor)
						{
							++it;
							continue;
						}
						auto ticket = it->first;
						it = watches.erase(it);
						publish(ticket, encoded);
					}
					return;
				}
				if (watches.empty()) return;
			}
			struct Output
			{
				Snapshot page;
				Payload encoded;
				Inputs inputs;
			};
			compute::Graph graph;
			auto product = page ? graph.input(Output{page, {}, published}) :
			                      graph.produce(
									  [mark = cursor, stock, prior = published](compute::Team& team,
										  ItemPin const& catalog, Catalog const& recipes) -> Result<Output>
									  {
										  Inputs inputs{catalog->revision, recipes->revision};
										  auto next = mark;
										  if (prior != Inputs{} && prior != inputs) ++next.revision;
										  auto page = join(team, next, stock, *catalog, *recipes);
										  if (!page) return std::unexpected(page.error());
										  return Output{std::move(*page), {}, inputs};
									  },
									  items.equipment(graph), recipes.acquire(graph));
			auto output = graph.produce(
				[serialize = !watches.empty()](compute::Team&, Output value) -> Result<Output>
				{
					if (serialize)
					{
						auto bytes = encode_arsenal(*value.page);
						if (bytes.empty()) return fail(Errc::invalid, "collection projection size");
						value.encoded = std::make_shared<std::string const>(std::move(bytes));
					}
					return value;
				},
				product);
			auto job = jobs.submit(std::move(graph), output,
				[this, mark = generation](Result<Output> result)
				{
					running.reset();
					if (stopped) return;
					if (mark != generation) return pump();
					if (!result) return reject(Fault::provider);
					if (!page) refresh = uv_now(&loop) + 86400000;
					published = result->inputs;
					cursor = result->page->cursor;
					page = std::move(result->page);
					encoded = std::move(result->encoded);
					pump();
				});
			if (!job) return reject(Fault::busy);
			running = std::move(*job);
		}
	};

	Collection::Collection() = default;
	Collection::~Collection() = default;
	void Collection::start(uv_loop_t& loop, Jobs& jobs, Reads& reads, Projections const& player, ItemSource& items,
		RecipeSource& recipes, std::uint64_t epoch, PublishPage send)
	{
		state_ = std::make_unique<State>(loop, jobs, reads, player, items, recipes, epoch, std::move(send));
	}
	void Collection::watch(std::uint64_t id, Cursor applied)
	{
		state_->watches.emplace(id, applied);
		state_->pump();
	}
	std::shared_ptr<Arsenal const> Collection::snapshot(Cursor cursor) const
	{
		auto& page = state_->page;
		return page && page->cursor == cursor && page->observed ? page : nullptr;
	}
	void Collection::read(std::uint64_t id, ReadUpgradeCards op)
	{
		compute::Graph graph;
		auto mods = std::ranges::any_of(op.keys, [](auto& k) { return !k.arcane; }) ? state_->items.mods(graph) :
		                                                                              graph.input(ModPin{});
		auto arcanes =
			std::ranges::any_of(op.keys, &UpgradeKey::arcane) ? state_->items.arcanes(graph) : graph.input(ModPin{});
		auto page = graph.produce(
			[keys = std::move(op.keys)](compute::Team&, ModPin const& mods, ModPin const& arcanes) -> Answer
			{
				if (mods && arcanes && mods->version != arcanes->version) return std::unexpected(Fault::conflict);
				UpgradeCards result;
				for (auto& key : keys)
				{
					auto& index = key.arcane ? arcanes : mods;
					auto it = index->entries.find(key.item);
					if (it == index->entries.end()) continue;
					auto& m = it->second;
					auto& row = result.cards.emplace_back(
						key, m.name, m.rarity, m.compatibility, m.image, m.polarity, m.limit, std::string{}, m.variant);
					if (key.rank && *key.rank < m.effects.size() && (!m.limit || *key.rank <= *m.limit))
						row.effects = m.effects[*key.rank];
				}
				return result;
			},
			mods, arcanes);
		state_->reads.submit(id, std::move(graph), page);
	}

	void Collection::read(std::uint64_t id, ReadUpgrades op)
	{
		auto& s = *state_;
		auto stock = s.player.inventory();
		if (!stock || !stock->upgrades || stock->upgrades->cursor != op.expected)
			return s.publish(id, std::unexpected(Fault::expired));
		compute::Graph graph;
		auto selected = op.arcanes ? s.items.arcanes(graph) : s.items.mods(graph);
		auto page = graph.produce(
			[op, upgrades = stock->upgrades, gear = stock->instances](
				compute::Team&, ModPin const& defs, ItemPin const& catalog) -> Answer
			{
				if (defs->version != catalog->version) return std::unexpected(Fault::expired);
				UpgradeInventory result{op.expected, op.arcanes, bool(gear), {}};
				std::map<std::string, std::set<std::string_view>, std::less<>> equipped;
				if (gear)
					for (auto& [_, piece] : gear->rows)
					{
						auto def = catalog->definitions.find(piece.item);
						auto& name = !piece.name.empty()               ? piece.name :
						             def == catalog->definitions.end() ? piece.item :
						                                                 def->second->name;
						for (auto& config : piece.configs)
							for (auto& slot : config.upgrades)
							{
								if (!slot.item.empty())
									equipped[Stock::Upgrades::key(slot.item, slot.rank)].insert(name);
							}
					}
				for (auto& [key, row] : upgrades->rows)
				{
					auto ref = defs->entries.find(row.item);
					if (ref == defs->entries.end() || ref->second.name.empty()) continue;
					auto& def = ref->second;
					auto& dst = result.items.emplace_back();
					dst.id = key;
					dst.item = row.item;
					dst.name = def.name;
					dst.image = def.image;
					dst.owned = row.owned;
					dst.rank = row.rank;
					dst.limit = def.limit;
					if (auto found = equipped.find(key); found != equipped.end())
						for (auto name : found->second) dst.equipped_in.emplace_back(name);
				}
				return result;
			},
			selected, s.items.equipment(graph));
		s.reads.submit(id, std::move(graph), page,
			[this, pin = stock->upgrades]
			{
				auto current = state_->player.inventory();
				return current && current->upgrades == pin;
			});
	}

	void Collection::read(std::uint64_t id, ReadDataset op)
	{
		state_->queries.emplace(id, std::move(op));
		state_->pump();
	}
	void Collection::cancel(std::uint64_t id)
	{
		state_->watches.erase(id);
		state_->queries.erase(id);
	}
	void Collection::changed()
	{
		++state_->cursor.revision;
		catalog_changed();
	}
	void Collection::catalog_changed()
	{
		state_->evict();
		state_->pump();
	}
	void Collection::expire()
	{
		auto& s = *state_;
		if (s.running || !s.page) return;
		auto now = uv_now(&s.loop);
		if (now >= s.refresh || (s.watches.empty() && s.queries.empty() && now - s.last >= 60000))
		{
			s.evict();
			s.pump();
		}
	}
	void Collection::stop()
	{
		if (!state_) return;
		state_->stopped = true;
		state_->watches.clear();
		state_->queries.clear();
		state_->evict();
	}
} // namespace retinue::service
