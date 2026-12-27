module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.warframe.market;
import retinue.daemon.warframe.projections;

namespace retinue::service
{
	namespace
	{
		using Row = Appraisals::Row;
		using ListingRow = IdentityGraph::Row;

		std::uint64_t count(Stock const& stock, std::string_view path)
		{
			auto found = stock.counts.find(path);
			return found == stock.counts.end() ? 0 : found->second;
		}

		struct Estimate
		{
			Arsenal const& arsenal;
			Prices const& prices;
			std::uint64_t now;
			PriceRequests& missing;
			bool refresh;

			void add(Row& row, std::string const& slug, std::uint64_t units = 1, std::string const& suffix = {}) const
			{
				auto found = prices.find(suffix.empty() ? slug : slug + suffix);
				auto* quote = found != prices.end() ? &found->second : nullptr;
				unsigned ttl = quote && quote->until > now ? unsigned(quote->until - now) : 0;
				if (!ttl && refresh)
				{
					PriceRequest book{slug, suffix};
					if (!std::ranges::contains(missing, book)) missing.push_back(std::move(book));
				}
				row.valid_for_ms = std::min(row.valid_for_ms, ttl);
				// Only a single listing has a bid. Mastery adds acquisition costs
				// across several books and deliberately has no listing slug.
				if (!row.slug.empty() && quote) row.bid = quote->summary.bid;
				if (!row.platinum || !quote || !quote->platinum ||
					*quote->platinum > (std::numeric_limits<std::uint64_t>::max() - *row.platinum) / units)
				{
					row.platinum.reset();
					return;
				}
				*row.platinum += *quote->platinum * units;
			}
		};

		void offer(Row& row, ListingRow const& listing, ListingRow const* parent, Stock const& stock,
			Estimate const& estimate, std::string const& suffix = {})
		{
			auto& [slug, item] = listing;
			row.slug = slug;
			row.name = item.name;
			row.image = item.component_image();
			row.ducats = item.ducats;
			if (item.vaulted || (parent && parent->second.vaulted)) row.vaulted = true;
			if (parent)
			{
				// Market set records often omit the vaulted flag. The Arsenal is
				// published in definition path order and has an explicit unknown.
				auto& items = estimate.arsenal.items;
				auto& path = parent->second.path;
				auto gear = std::ranges::lower_bound(items, path, {}, &Arsenal::Item::id);
				if (gear != items.end() && gear->id == path && gear->vaulted) row.vaulted = gear->vaulted;
			}
			if (parent && stock.equipment)
			{
				auto facts = stock.equipment->find(parent->second.path);
				row.mastered = facts != stock.equipment->end() && facts->second.xp >= parent->second.mastery;
			}
			estimate.add(row, slug, 1, suffix);
		}

		// The market publishes one unrefined gameRef per family. Only accept a
		// suffix when that exact parent advertises the matching refinement.
		IdentityGraph::Part const* stack_listing(
			IdentityGraph const& graph, std::string_view path, MarketVariant& filter)
		{
			if (auto match = graph.paths.find(path); match != graph.paths.end()) return match->second;
			if (!path.contains("/Projections/")) return nullptr;
			static constexpr struct
			{
				std::string_view suffix, subtype;
			} grades[] = {
				{"Bronze", "intact"}, {"Silver", "exceptional"}, {"Gold", "flawless"}, {"Platinum", "radiant"}};
			for (auto [suffix, subtype] : grades)
			{
				if (!path.ends_with(suffix)) continue;
				auto match = graph.paths.find(path.substr(0, path.size() - suffix.size()));
				if (match == graph.paths.end()) return nullptr;
				filter.subtype = subtype;
				return match->second;
			}
			return nullptr;
		}

		// Only the exact blueprint or component listed for sale counts towards a
		// tradable set. A built component can satisfy crafting, but cannot be sold.
		bool set_value(Row& row, IdentityGraph const& graph, Stock const& stock, Estimate const& estimate)
		{
			auto parent = graph.roots.find(row.item);
			if (parent == graph.roots.end() || !parent->second) return false;
			auto family = graph.families.find(parent->second);
			if (family == graph.families.end() || family->second.size() < 2) return false;
			std::uint64_t sets = std::numeric_limits<std::uint64_t>::max();
			unsigned ducats = 0;
			bool present = false;
			for (auto* part : family->second)
			{
				auto& [slug, item] = *part->item;
				if (!part->required || graph.paths.at(item.path) != part ||
					item.ducats > (10000 - ducats) / part->required)
					return false;
				auto owned = count(stock, item.path);
				present |= owned != 0;
				sets = std::min(sets, owned / part->required);
				ducats += item.ducats * part->required;
				row.components.emplace_back(item.path, slug, item.name, item.component_image(), part->required, owned);
			}
			if (!present) return false;
			row.sets = sets;
			offer(row, *parent->second, parent->second, stock, estimate);
			row.ducats = ducats;
			return true;
		}

		bool acquisition(Row& row, IdentityGraph const& graph, Arsenal::Item const& item, Estimate const& estimate)
		{
			if (item.owned || item.rank >= item.rank_limit) return false;
			// Repeated slots draw on the same blueprint stack. First coalesce their
			// deficits after the Arsenal's per-slot allocation of built material.
			struct Need
			{
				Arsenal::Component const* part{};
				std::uint64_t units{};
			};
			std::map<std::string_view, Need> needs;
			for (auto& part : item.components)
			{
				if (part.required == part.allocated) continue;
				auto& need = needs[part.id];
				need.part = &part;
				need.units += part.required - part.allocated;
			}
			std::vector<std::pair<std::string const*, std::uint64_t>> offers;
			for (auto& [id, need] : needs)
			{
				auto& part = *need.part;
				if (part.blueprints >= need.units) continue;
				auto path = graph.paths.find(id);
				if (path != graph.paths.end() && !path->second) return false;
				auto* match = path == graph.paths.end() ? nullptr : path->second;
				for (auto& recipe : part.recipes)
				{
					auto candidate = graph.paths.find(recipe);
					if (candidate == graph.paths.end()) continue;
					if (!candidate->second || (match && match != candidate->second)) return false;
					match = candidate->second;
				}
				if (!match)
				{
					if (part.tradable) return false;
					continue;
				}
				offers.emplace_back(&match->item->first, need.units - part.blueprints);
			}
			if (offers.empty() || offers.size() > 24) return false;
			for (auto [slug, units] : offers) estimate.add(row, *slug, units);
			return true;
		}
	} // namespace

	Projection appraise(IdentityGraph const& graph, Stock const& stock, Arsenal const& arsenal, Prices const& prices,
		ReadAppraisals const& read, std::uint64_t now)
	{
		Appraisals page{arsenal.cursor, read.scope, {}};
		PriceRequests missing;
		Estimate estimate{arsenal, prices, now, missing, !read.focus.empty()};
		auto entry = [&](std::string const& id) -> Row&
		{
			auto& row = page.items.emplace_back();
			row.item = id;
			row.platinum = 0;
			row.valid_for_ms = std::numeric_limits<unsigned>::max();
			return row;
		};
		if (read.scope == AppraisalScope::upgrades)
		{
			if (!stock.upgrades) return {std::unexpected(Fault::busy), {}};
			for (auto& [key, upgrade] : stock.upgrades->rows)
			{
				if (!upgrade.rank || (estimate.refresh && key != read.focus)) continue;
				auto match = graph.paths.find(upgrade.item);
				if (match == graph.paths.end() || !match->second) continue;
				auto& listing = *match->second->item;
				MarketVariant variant;
				variant.rank = upgrade.rank;
				if (!listing.second.subtypes.empty()) variant.subtype = "regular";
				auto suffix = query_suffix(listing.second, variant);
				if (!suffix) continue;
				auto& row = entry(key);
				offer(row, listing, nullptr, stock, estimate, *suffix);
				row.subtype = std::move(variant.subtype);
			}
		}
		else if (read.scope == AppraisalScope::stacks)
		{
			for (auto& stack : arsenal.stacks)
			{
				if (estimate.refresh && stack.id != read.focus) continue;
				MarketVariant variant;
				auto* found = stack_listing(graph, stack.id, variant);
				if (!found || found->item->second.limits.rank) continue;
				auto suffix = query_suffix(found->item->second, variant);
				if (!suffix) continue;
				auto& row = entry(stack.id);
				offer(row, *found->item, found->parent, stock, estimate, *suffix);
				if (!variant.subtype.empty())
				{
					row.subtype = std::move(variant.subtype);
					row.name += " (" + row.subtype + ")";
				}
			}
		}
		else
			for (auto& item : arsenal.items)
			{
				if (estimate.refresh && item.id != read.focus) continue;
				auto& row = entry(item.id);
				auto include = read.scope == AppraisalScope::sets ?
				                   set_value(row, graph, stock, estimate) :
				                   arsenal.equipment_observed && acquisition(row, graph, item, estimate);
				if (!include) page.items.pop_back();
			}
		if (estimate.refresh && page.items.empty()) return {std::unexpected(Fault::invalid), {}};
		return {std::move(page), std::move(missing)};
	}
} // namespace retinue::service
