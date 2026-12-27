module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <limits>

module retinue.daemon.warframe.market;
import retinue.daemon.warframe.projections;

namespace retinue::service
{
	namespace
	{
		// The best of n independent rolls is at most v iff all n rolls are at most v.
		std::optional<double> best(std::vector<Reward> const& rewards, unsigned squad, auto price)
		{
			if (rewards.empty()) return {};
			std::vector<std::pair<unsigned, double>> distribution;
			double total = 0;
			for (auto const& reward : rewards)
			{
				auto amount = price(reward);
				if (!amount) return {};
				distribution.emplace_back(*amount, reward.chance);
				total += reward.chance;
			}
			std::ranges::sort(distribution);
			double cumulative = 0, previous = 0, result = 0;
			for (auto [value, chance] : distribution)
			{
				cumulative += chance / total;
				double probability = std::pow(cumulative, squad);
				result += value * (probability - previous);
				previous = probability;
			}
			return result;
		}

		struct Evaluation
		{
			std::optional<double> platinum, ducats;
			std::optional<unsigned> displayed_platinum;
		};

		std::optional<unsigned> display(std::optional<double> value)
		{
			return value.transform([](double amount) { return unsigned(std::round(amount)); });
		}

		// Keep precision until after the comparison: two equal displayed prices
		// can have very different returns for the remaining trace cost.
		void compare_upgrades(RelicSelection::Row& row, std::array<Evaluation, 8> const& values)
		{
			std::optional<Evaluation> radiant;
			for (std::size_t i = 0; i < row.refinements.size(); ++i)
			{
				if (row.refinements[i].grade != "Radiant") continue;
				if (!radiant) radiant = values[i];
				else
				{
					if (radiant->platinum != values[i].platinum) radiant->platinum.reset();
					if (radiant->ducats != values[i].ducats) radiant->ducats.reset();
				}
			}
			if (!radiant) return;
			for (std::size_t i = 0; i < row.refinements.size(); ++i)
			{
				auto& grade = row.refinements[i];
				double cost = grade.grade == "Intact"      ? 100 :
				              grade.grade == "Exceptional" ? 75 :
				              grade.grade == "Flawless"    ? 50 :
				                                             0;
				if (!cost) continue;
				if (values[i].platinum && radiant->platinum)
					grade.platinum_gain = (*radiant->platinum - *values[i].platinum) / cost;
				if (values[i].ducats && radiant->ducats)
					grade.ducat_gain = (*radiant->ducats - *values[i].ducats) / cost;
			}
		}

		std::optional<unsigned> price(Reward const& reward, Prices const& prices)
		{
			if (reward.forma) return 2;
			auto it = prices.find(reward.slug);
			if (it == prices.end()) return {};
			return it->second.platinum;
		}

		Evaluation evaluate(Variant const& variant, Prices const& prices, unsigned squad)
		{
			bool complete = true, quoted = false;
			auto platinum = best(variant.rewards, squad,
				[&](Reward const& reward) -> std::optional<unsigned>
				{
					auto amount = price(reward, prices);
					if (!amount) complete = false;
					else if (!reward.forma) quoted = true;
					return amount.value_or(0);
				});
			// Keep unquoted probability in the estimate, but never compare partial values for upgrades.
			Evaluation value;
			if (complete) value.platinum = platinum;
			if (complete || quoted) value.displayed_platinum = display(platinum);
			value.ducats = best(
				variant.rewards, squad, [](Reward const& reward) -> std::optional<unsigned> { return reward.ducats; });
			return value;
		}

		std::uint64_t owned(Stock const* stock, std::string_view key)
		{
			if (!stock || key.empty()) return 0;
			auto it = stock->counts.find(key);
			return it == stock->counts.end() ? 0 : it->second;
		}

		using Row = RelicSelection::Row;

		void describe(Row& row, std::string const& path, Variant const& relic)
		{
			row.item = path;
			row.family = relic.family;
			row.image = relic.image;
		}

		void selection(RelicSelection& page, RelicTable const& index, Stock const& stock, Prices const& prices,
			std::string const& era)
		{
			struct Candidate
			{
				Variant const* relic;
				std::string const* key;
				std::uint64_t count;
				bool complete;
				std::optional<unsigned> platinum, ducats;
			};
			std::vector<Candidate> candidates;
			for (auto const& [key, count] : stock.counts)
			{
				if (!count) continue;
				auto it = index.variants.find(key);
				if (it == index.variants.end()) continue;
				auto const& relic = it->second;
				if (era != "all" && era != relic.era) continue;

				// Unquoted drops retain their probability at zero value. This is a
				// lower bound for selection, not a quote for a refinement upgrade.
				unsigned priced = 0, priceable = 0;
				auto platinum = best(relic.rewards, 4,
					[&](Reward const& reward) -> std::optional<unsigned>
					{
						auto amount = price(reward, prices);
						if (amount) ++priced;
						if (reward.forma || !reward.slug.empty()) ++priceable;
						return amount.value_or(0);
					});
				auto ducats = best(
					relic.rewards, 4, [](Reward const& reward) -> std::optional<unsigned> { return reward.ducats; });
				candidates.push_back({&relic, &key, count, priced && priced == priceable,
					priced ? display(platinum) : std::nullopt, display(ducats)});
			}
			auto limit = std::min<std::size_t>(32, candidates.size());
			std::ranges::partial_sort(candidates, candidates.begin() + limit, std::greater{},
				[](Candidate const& c) { return std::tie(c.complete, c.platinum, c.ducats, c.relic->name, *c.key); });
			page.items.reserve(limit);
			for (std::size_t i = 0; i < limit; ++i)
			{
				auto const& c = candidates[i];
				auto& row = page.items.emplace_back(c.relic->name, c.count, c.relic->vaulted, c.platinum, c.ducats);
				describe(row, *c.key, *c.relic);
			}
		}

		Projection planner(RelicSelection page, RelicTable const& index, Stock const* stock, Prices const& prices,
			ReadRelics const& read, std::uint64_t now, Identities const& identities)
		{
			Projection result;
			auto begin = index.families.begin(), end = index.families.end();
			if (!read.focus.empty())
			{
				auto match = index.variants.find(read.focus);
				if (match == index.variants.end()) return {std::unexpected(Fault::invalid), {}};
				begin = index.families.find(match->second.group());
				if (begin == end || begin->second.front() != read.focus) return {std::unexpected(Fault::invalid), {}};
				end = begin;
				++end;
			}
			for (auto it = begin; it != end; ++it)
			{
				auto const& [name, paths] = *it;
				auto const& first = index.variants.at(paths.front());
				if (read.era != "all" && read.era != first.family) continue;
				if (!read.include_unowned &&
					std::ranges::none_of(paths, [&](auto& key) { return owned(stock, key) > 0; }))
					continue;
				auto& row = page.items.emplace_back(name, 0, true);
				describe(row, paths.front(), first);
				std::array<Evaluation, 8> values;
				if (paths.size() > values.size()) return {std::unexpected(Fault::provider), {}};
				for (auto const& path : paths)
				{
					auto const& relic = index.variants.at(path);
					auto count = owned(stock, path);
					if (count > std::numeric_limits<std::uint64_t>::max() - row.owned)
						return {std::unexpected(Fault::provider), {}};
					row.owned += count;
					row.vaulted &= relic.vaulted;
					// The catalog never spends order-book credit. A visible row
					// owns all of its variants, even if their drops differ.
					for (auto& drop : relic.rewards)
					{
						if (drop.slug.empty()) continue;
						auto quote = prices.find(drop.slug);
						auto until = quote == prices.end() ? 0 : quote->second.until;
						auto remaining = until > now ? unsigned(until - now) : 0u;
						row.valid_for_ms = std::min(row.valid_for_ms.value_or(remaining), remaining);
						if (!remaining && read.fetch_prices && result.missing.size() < 24 &&
							!std::ranges::contains(result.missing, drop.slug, &PriceRequest::slug))
							result.missing.emplace_back(drop.slug);
					}
					auto& value = values[row.refinements.size()];
					value = evaluate(relic, prices, read.squad_size);
					auto& grade = row.refinements.emplace_back(
						path, relic.grade, count, value.displayed_platinum, display(value.ducats));
					row.platinum = std::max(row.platinum, grade.platinum);
					row.ducats = std::max(row.ducats, grade.ducats);
					if (row.rewards.empty() && !relic.rewards.empty())
					{
						row.rewards = relic.rewards;
						for (auto& reward : row.rewards)
						{
							reward.owned = owned(stock, reward.item);
							if (!reward.forma) reward.platinum = price(reward, prices);
						}
					}
				}
				compare_upgrades(row, values);
				if (stock && identities && read.focus.empty() && !reward_progress(*identities, *stock, row))
					return {std::unexpected(Fault::provider), {}};
				if (row.valid_for_ms == 0) page.needs_prices = true;
			}
			if (!read.focus.empty() && page.items.empty()) return {std::unexpected(Fault::invalid), {}};
			result.page = std::move(page);
			return result;
		}
	} // namespace

	Projection recommend(RelicIndex const& index, Stock const* stock, Prices const& prices, ReadRelics const& read,
		std::uint64_t now, Identities const& identities)
	{
		Projection result;
		RelicSelection page;
		page.observed = stock != nullptr;
		page.traces = owned(stock, "/Lotus/Types/Items/MiscItems/VoidTearDrop");
		page.planner = read.planner;
		if (read.planner) return planner(std::move(page), *index, stock, prices, read, now, identities);
		if (stock) selection(page, *index, *stock, prices, read.era);
		unsigned targets = 0;
		for (auto const& row : page.items)
		{
			if (targets == 4 || result.missing.size() == 24) break;
			auto const& rewards = index->variants.at(row.item).rewards;
			auto before = result.missing.size();
			for (auto const& reward : rewards)
			{
				if (result.missing.size() == 24) break;
				if (reward.slug.empty()) continue;
				auto it = prices.find(reward.slug);
				if ((it == prices.end() || it->second.until <= now) &&
					!std::ranges::contains(result.missing, reward.slug, &PriceRequest::slug))
					result.missing.emplace_back(reward.slug);
			}
			if (result.missing.size() > before) ++targets;
		}
		page.needs_prices = !result.missing.empty();
		result.page = std::move(page);
		return result;
	}
} // namespace retinue::service
