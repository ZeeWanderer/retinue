module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.warframe.market;
import retinue.daemon.warframe.projections;
import retinue.daemon.warframe.catalog;

namespace retinue::service
{
	namespace
	{
		using Row = Listings::value_type;
		using Badges = KioskInventory::Badges;
		using Part = IdentityGraph::Part;
		std::string key(std::string_view name)
		{
			std::string result;
			for (unsigned char c : name)
			{
				if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
				if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) result += c;
			}
			return result;
		}
		// Reward OCR is the only fuzzy path. Never infer a price for a short
		// fragment, a duplicate key, or two similarly plausible candidates.
		Part const* resolve(IdentityGraph const& graph, std::string_view label)
		{
			auto query = key(label);
			if (auto exact = graph.names.find(query); exact != graph.names.end()) return exact->second;
			constexpr unsigned max_label = 96;
			if (query.size() < 6 || query.size() > max_label || query.starts_with("forma") ||
				query.starts_with("f0rma"))
				return nullptr;
			Part const* result = nullptr;
			unsigned best = 0, second = 0;
			std::array<unsigned, max_label + 1> row;
			for (auto& [candidate, part] : graph.names)
			{
				unsigned length = unsigned(std::max(query.size(), candidate.size()));
				if (candidate.size() > max_label || std::min(query.size(), candidate.size()) * 100 < length * 62)
					continue;
				for (unsigned i = 0; i <= query.size(); ++i) row[i] = i;
				for (char c : candidate)
				{
					auto diagonal = row[0]++;
					for (unsigned i = 1; i <= query.size(); ++i)
					{
						auto cost = diagonal + (c != query[i - 1]);
						diagonal = std::exchange(row[i], std::min(cost, 1 + std::min(row[i], row[i - 1])));
					}
				}
				auto distance = row[query.size()];
				auto confidence = 10000 - (distance * 10000 + length / 2) / length;
				if (confidence > best)
				{
					second = best;
					best = confidence;
					result = distance <= 2 || confidence >= 7200 ? part : nullptr;
				}
				else second = std::max(second, confidence);
			}
			return best >= second + 400 ? result : nullptr;
		}
		std::optional<Badges> progress(Stock const& stock, std::string_view path, unsigned threshold)
		{
			if (!stock.equipment) return {};
			auto it = stock.equipment->find(path);
			if (it == stock.equipment->end()) return Badges{};
			auto& facts = it->second;
			return Badges{facts.owned != 0, facts.xp >= threshold, facts.subsumed};
		}
		std::optional<Badges> progress(Stock const& stock, Row const* parent)
		{
			if (!parent) return {};
			return progress(stock, parent->second.path, parent->second.mastery);
		}
		std::optional<Badges> progress(Stock const& stock, Definition const& root)
		{
			return progress(stock, root.id, 5 * root.mastery_per_rank() * root.ranks * root.ranks);
		}
		std::string_view recipe_key(std::string_view path)
		{
			for (std::string_view suffix : {"Blueprint", "Component"})
				if (path.ends_with(suffix)) path.remove_suffix(suffix.size());
			return path;
		}
		bool pending(Stock const& stock, Definition const& root, RecipeTable const& recipes)
		{
			if (!stock.profile) return false;
			for (auto& recipe : stock.profile->pending)
			{
				auto output = recipes.outputs.find(recipe);
				if (output != recipes.outputs.end() && output->second == root.id) return true;
				for (auto& component : root.parts)
					if (recipe_key(component.item) == recipe_key(recipe) ||
						(output != recipes.outputs.end() && component.item == output->second))
						return true;
			}
			return false;
		}
		std::optional<bool> vault_state(RelicIndex const& relics, std::vector<Part const*> const& family)
		{
			if (!relics || family.empty()) return {};
			bool complete = true;
			for (auto& [_, variant] : relics->variants)
			{
				if (variant.vaulted) continue;
				if (variant.rewards.empty()) complete = false;
				for (auto& drop : variant.rewards)
				{
					if (drop.forma) continue;
					if (drop.slug.empty()) complete = false;
					else if (std::ranges::any_of(
								 family, [&](Part const* part) { return part->item->first == drop.slug; }))
						return false;
				}
			}
			if (!complete) return {};
			return true;
		}
		std::uint64_t count(Stock const& stock, std::string_view name)
		{
			auto it = stock.counts.find(name);
			return it != stock.counts.end() ? it->second : 0;
		}
		std::optional<Sale> sale(Prices const& prices, Row const& item, std::uint64_t now)
		{
			auto it = prices.find(item.first);
			if (it == prices.end()) return {};
			auto& quote = it->second;
			return Sale{item.first, quote.platinum, unsigned(quote.until - std::min(now, quote.until))};
		}
	} // namespace

	IdentityGraph::Part const* IdentityGraph::component(std::string_view path) const
	{
		Part const* match = nullptr;
		auto include = [&](std::string_view id)
		{
			auto it = paths.find(id);
			if (it == paths.end()) return true;
			if (!it->second || (match && match != it->second)) return false;
			match = it->second;
			return true;
		};
		if (!include(path)) return nullptr;
		auto [first, end] = recipes->blueprints.equal_range(path);
		for (; first != end; ++first)
			if (!include(first->second)) return nullptr;
		return match;
	}

	Result<Identities> identify(Items items, Catalog recipes)
	{
		auto result = std::make_shared<IdentityGraph>();
		if (!items) items = std::make_shared<Listings const>();
		result->items = items;
		result->recipes = recipes;
		auto& roots = result->roots;
		for (auto& item : *items)
		{
			auto& data = item.second;
			if (!data.set || data.path.empty()) continue;
			if (auto [it, ok] = roots.emplace(data.path, &item); !ok) it->second = nullptr;
		}
		std::map<std::string_view, std::pair<Row const*, unsigned>> uses;
		for (auto& recipe : recipes->items)
		{
			auto root = roots.find(recipe.result);
			if (root == roots.end()) continue;
			for (auto& ingredient : recipe.parts)
			{
				auto value = std::pair{root->second, ingredient.required};
				auto [prior, inserted] = uses.emplace(recipes->materials[ingredient.index], value);
				if (!inserted && prior->second != value) prior->second = {};
			}
		}
		for (auto& item : *items)
		{
			auto& data = item.second;
			if (data.set || data.path.empty() || data.name.empty()) continue;
			auto output = recipes->outputs.find(data.path);
			std::string_view built = output != recipes->outputs.end() ? output->second : std::string_view{};
			auto path = built.empty() ? std::string_view(data.path) : built;
			auto primary = roots.find(path);
			// A finished weapon can itself be an ingredient in another weapon.
			// Its own blueprint belongs to its own set, never that second set.
			auto& part = result->parts.emplace_back(&item, nullptr, built, 1u, primary != roots.end());
			if (part.primary) part.parent = primary->second;
			else if (auto use = uses.find(path); use != uses.end() && use->second.first)
			{
				part.parent = use->second.first;
				part.required = use->second.second;
			}
		}
		for (auto& part : result->parts)
		{
			result->slugs.emplace(part.item->first, &part);
			auto [path, unique] = result->paths.emplace(part.item->second.path, &part);
			if (!unique) path->second = nullptr;
			if (part.parent) result->families[part.parent].push_back(&part);
			auto [it, inserted] = result->names.emplace(key(part.item->second.name), &part);
			if (!inserted) it->second = nullptr;
		}
		return result;
	}

	namespace
	{
		KioskInventory kiosk(IdentityGraph const& graph, Stock const& stock, ItemPin const& gear, Prices const& prices,
			std::uint64_t now)
		{
			// Built parts and their blueprints share progress but not trade identity.
			std::map<std::string_view, KioskInventory::Row> rows;
			if (gear)
			{
				for (auto& [_, root] : gear->definitions)
				{
					if (!root->prime) continue;
					for (auto& ref : root->parts)
					{
						auto match = gear->definitions.find(ref.item);
						auto* def = match != gear->definitions.end() ? match->second : nullptr;
						auto ducats = def && def->ducats ? def->ducats : ref.ducats;
						if (!ducats) continue;
						auto name = def ? root->component_name(*def) : ref.name;
						if (name.empty()) continue;
						if (!def && !name.starts_with(root->name + " ")) name = root->name + " " + name;
						auto include = [&](std::string_view path, bool blueprint)
						{
							if (!count(stock, path)) return;
							auto [it, unique] = rows.try_emplace(path);
							auto& row = it->second;
							if (!unique)
							{
								// A shared ingredient is not evidence of one particular parent.
								row.parent.reset();
								return;
							}
							row.name = name;
							if (blueprint && !name.ends_with(" Blueprint")) row.name += " Blueprint";
							row.ducats = ducats;
							row.parent = progress(stock, *root);
						};
						include(ref.item, false);
						auto [first, last] = graph.recipes->blueprints.equal_range(ref.item);
						for (; first != last; ++first) include(first->second, true);
					}
				}
			}
			for (auto& part : graph.parts)
			{
				auto& [slug, item] = *part.item;
				if (graph.paths.at(item.path) != &part) continue;
				auto badges = part.primary ? std::nullopt : progress(stock, part.parent);
				if (count(stock, item.path) && (item.ducats || rows.contains(item.path)))
				{
					auto [it, added] = rows.try_emplace(item.path);
					auto& row = it->second;
					if (added)
					{
						row.ducats = item.ducats;
						row.parent = badges;
					}
					row.slug = slug;
					row.name = item.name;
					row.quote = sale(prices, *part.item, now);
				}
				constexpr std::string_view suffix = " Blueprint";
				if (item.ducats && !part.primary && !part.built.empty() && part.built != item.path &&
					item.name.ends_with(suffix) && count(stock, part.built))
					rows.try_emplace(part.built, item.name.substr(0, item.name.size() - suffix.size()), item.ducats,
						std::string{}, badges, std::optional<Sale>{});
			}
			KioskInventory page;
			for (auto& [_, row] : rows)
				if (row.name.size() <= 256 && !row.name.contains('\0')) page.items.push_back(std::move(row));
			return page;
		}

		Result<std::uint64_t> available(Stock const& stock, Part const& part)
		{
			auto& path = part.item->second.path;
			auto quantity = count(stock, path);
			if (!part.primary && !part.built.empty() && part.built != path)
			{
				auto built = count(stock, part.built);
				if (built > std::numeric_limits<std::uint64_t>::max() - quantity)
					return fail(Errc::invalid, "component count overflow");
				quantity += built;
			}
			return quantity;
		}
	} // namespace

	Status reward_progress(IdentityGraph const& graph, Stock const& stock, RelicSelection::Row& row)
	{
		// A known missing slot disproves 'all' even if a different slot has
		// ambiguous evidence. An exact missing count needs every relevant slot.
		auto include = [](std::optional<bool>& all, std::optional<bool> value)
		{
			if (all != false && value != true) all = value;
		};
		if (row.rewards.empty()) return {};
		row.all_parts = row.all_equipment = true;
		row.missing_for_mastery = 0;
		for (auto& reward : row.rewards)
		{
			if (reward.forma) continue;
			auto match = graph.slugs.find(reward.slug);
			if (match != graph.slugs.end())
			{
				auto& part = *match->second;
				if (part.parent && (reward.item == part.item->second.path || reward.item == part.built))
				{
					auto quantity = available(stock, part);
					if (!quantity) return std::unexpected(quantity.error());
					reward.owned = *quantity;
					reward.required = part.required;
					reward.equipment = part.parent->second.path;
					if (auto state = progress(stock, part.parent))
						reward.equipment_complete = state->owned || state->mastered;
				}
			}
			std::optional<bool> enough;
			if (reward.required) enough = reward.owned >= *reward.required;
			include(row.all_parts, enough);
			include(row.all_equipment, reward.equipment_complete);
			if (enough == true || reward.equipment_complete == true) continue;
			if (!enough || !reward.equipment_complete) row.missing_for_mastery.reset();
			else if (row.missing_for_mastery) ++*row.missing_for_mastery;
		}
		return {};
	}

	Projection project_items(Identities const& graph, Stock const& stock, Prices const& prices, ReadParts const* read,
		std::uint64_t now, ItemPin const& gear, RelicIndex const& relics)
	{
		if (graph->parts.empty() && (read || !gear)) return {std::unexpected(Fault::provider), {}};
		if (!read) return {kiosk(*graph, stock, gear, prices, now), {}};
		Projection out;

		Parts page;
		if (stock.profile) page.platinum = stock.profile->platinum;
		page.ducats = count(stock, "/Lotus/Types/Items/MiscItems/PrimeBucks");
		page.forma_blueprints = count(stock, "/Lotus/Types/Recipes/Components/FormaBlueprint");
		auto lookup = [&](Row const& row)
		{
			auto quote = sale(prices, row, now);
			if ((!quote || !quote->valid_for_ms) && out.missing.size() < 24 &&
				!std::ranges::contains(out.missing, row.first, &PriceRequest::slug))
				out.missing.emplace_back(row.first);
			return quote;
		};
		for (auto& label : read->labels)
		{
			auto& match = page.items.emplace_back();
			match.label = label;
			auto* entry = resolve(*graph, label);
			if (!entry) continue;
			auto& part = *entry;
			auto& [slug, item] = *part.item;
			match.slug = slug;
			match.name = item.name;
			match.ducats = item.ducats;
			match.vaulted = item.vaulted || (part.parent && part.parent->second.vaulted);
			match.part = lookup(*part.item);
			if (!part.parent) continue;
			match.set_slug = part.parent->first;
			match.set_price = lookup(*part.parent);
			auto family = graph->families.find(part.parent);
			Definition const* root = nullptr;
			if (gear)
			{
				auto it = gear->definitions.find(part.parent->second.path);
				if (it != gear->definitions.end()) root = it->second;
			}
			if (auto badges = root ? progress(stock, *root) : progress(stock, part.parent))
				match.crafted = badges->owned || badges->mastered;
			if (root && pending(stock, *root, *graph->recipes)) match.crafted = true;
			if (root && root->vaulted) match.vaulted = *root->vaulted;
			else if ((root && root->prime) || std::ranges::contains(item.tags, "prime"))
			{
				if (!relics) out.needs_relics = true;
				else if (auto value = vault_state(relics, family->second)) match.vaulted = *value;
			}
			for (auto* member : family->second)
			{
				auto& [id, data] = *member->item;
				auto owned = available(stock, *member);
				if (!owned) return {std::unexpected(Fault::invalid), {}};
				match.components.emplace_back(id, data.name, data.component_image(), member->required, *owned);
			}
		}
		page.needs_prices = !out.missing.empty();
		out.page = std::move(page);
		return out;
	}
} // namespace retinue::service
