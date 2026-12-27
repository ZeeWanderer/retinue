module;
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.collection.catalog;
namespace retinue::wfgui
{
	std::span<Category const> categories(Page page)
	{
		static constexpr Category foundry[] = {{"All", "ui/all"}, {"Warframe", "categories/warframe"},
			{"Primary", "categories/primary"}, {"Secondary", "categories/secondary"}, {"Melee", "categories/melee"},
			{"Modular", "categories/modular"}, {"Arch", "categories/arch"}, {"Companion", "categories/companion"}};
		static constexpr Category mastery[] = {{"All", "ui/all"}, {"Warframes", "categories/warframe"},
			{"Weapons", "categories/primary"}, {"Companions", "categories/companion"}};
		static constexpr Category inventory[] = {{"Parts", "ui/all"}, {"Relics", "categories/relics"},
			{"Mods", "categories/mods"}, {"Arcanes", "categories/arcanes"}, {"Misc", "categories/misc"},
			{"Sets", "categories/sets"}};
		static constexpr Category relics[] = {{"All", "ui/all"}, {"Lith", "activity/lith"}, {"Meso", "activity/meso"},
			{"Neo", "activity/neo"}, {"Axi", "activity/axi"}, {"Requiem", "activity/requiem"}, {"Vanguard", "V"}};
		switch (page)
		{
		case Page::foundry: return foundry;
		case Page::mastery: return mastery;
		case Page::inventory: return inventory;
		case Page::relics: return relics;
		default: return {};
		}
	}
	std::span<Facet const> facets(Page page, unsigned category)
	{
		using enum Facet;
		static constexpr Facet all[] = {
			prime, mastered, owned, vaulted, ready, mastery, ingredient, favorite, shards, incarnon};
		static constexpr Facet training[] = {prime, vaulted, owned, favorite};
		static constexpr Facet stock[] = {prime, mastered, vaulted, duplicates, complete};
		static constexpr Facet ranked[] = {duplicates, equipped, maxed, favorite};
		static constexpr Facet drops[] = {owned, vaulted, parts, equipment, copies, favorite};
		switch (page)
		{
		case Page::foundry: return all;
		case Page::mastery: return training;
		case Page::inventory:
			if (ranked_tab(category)) return ranked;
			return std::span{stock}.first(category == 5 ? 5 : 4);
		case Page::relics: return drops;
		default: return {};
		}
	}
	std::span<Ordering const> orderings(Page page, unsigned category)
	{
		static constexpr Ordering ranked[] = {
			{Sort::name, "Name"}, {Sort::amount, "Owned"}, {Sort::platinum, "Platinum"}, {Sort::rank, "Rank"}};
		if (page == Page::inventory && ranked_tab(category)) return ranked;
		static constexpr Ordering inventory[] = {{Sort::name, "Name"}, {Sort::amount, "Owned"},
			{Sort::platinum, "Platinum"}, {Sort::ducats, "Ducats"}, {Sort::ratio, "Ducats / platinum"},
			{Sort::completion, "Set completion"}};
		if (page == Page::inventory) return std::span{inventory}.first(category == 5 ? 6 : 5);
		static constexpr Ordering choices[] = {{Sort::name, "Name"}, {Sort::amount, "Owned"},
			{Sort::platinum, "Platinum"}, {Sort::ducats, "Ducats"}, {Sort::missing, "Missing for mastery"},
			{Sort::platinum_gain, "Upgrade: platinum"}, {Sort::ducat_gain, "Upgrade: ducats"}};
		return std::span{choices}.first(page == Page::relics ? std::size(choices) : 2);
	}
	Ordering Filter::ordering(Page page) const
	{
		// A tab can temporarily hide the selected field without changing the user's choice.
		auto options = orderings(page, category);
		auto selected = std::ranges::find(options, sort, &Ordering::sort);
		return selected == options.end() ? options.front() : *selected;
	}
	std::string const& Card::id() const
	{
		if (upgrade) return upgrade->id;
		return stack ? stack->id : relic ? relic->item : equipment->id;
	}
	std::string const& Card::name() const
	{
		if (upgrade) return upgrade->name;
		if (stack && appraisal && !appraisal->name.empty()) return appraisal->name;
		return stack ? (stack->name.empty() ? stack->id : stack->name) : relic ? relic->name : equipment->name;
	}
	std::string const& Card::image() const
	{
		if (upgrade) return upgrade->image.empty() && appraisal ? appraisal->image : upgrade->image;
		if (stack) return stack->image.empty() && appraisal ? appraisal->image : stack->image;
		return relic ? relic->image : equipment->image;
	}
	ItemTarget Card::target() const
	{
		ItemTarget result{upgrade ? upgrade->item : id(), name(),
			appraisal ? appraisal->slug :
			stack     ? stack->slug :
						std::string{}};
		if (appraisal)
		{
			result.variant.subtype = appraisal->subtype;
			if (upgrade) result.variant.rank = upgrade->rank;
		}
		return result;
	}

	namespace
	{
		using Item = service::Arsenal::Item;
		unsigned group(Item const& item)
		{
			auto& c = item.category;
			if (c == "Warframes") return 1;
			if (c.starts_with("Arch")) return 6;
			if (c == "Pets" || c == "Sentinels" || c == "Companions" || item.type.contains("Sentinel")) return 7;
			if (item.type.contains("Component") || c == "Modular") return 5;
			if (c == "Primary") return 2;
			if (c == "Secondary") return 3;
			if (c == "Melee") return 4;
			return 0;
		}
		unsigned mastery_group(Item const& item)
		{
			auto& c = item.category;
			if (c == "Warframes" || c == "Archwing") return 0;
			if (c == "Pets" || c == "Sentinels" || c == "Companions") return 2;
			return 1;
		}
		unsigned inventory_group(service::Arsenal::Stack const& stack)
		{
			auto& c = stack.category;
			if (c == "Relics" || stack.id.contains("/Projections/")) return 1;
			if (c == "Mods") return 2;
			if (c == "Arcanes") return 3;
			if (c == "Components" || stack.name.contains("Blueprint") || stack.name.contains(" Prime ")) return 0;
			return 4;
		}
		bool matches(std::string_view name, std::string_view query)
		{
			return query.empty() || std::search(name.begin(), name.end(), query.begin(), query.end(),
										[](char a, char b)
										{
											auto fold = [](char c)
											{
												return c >= 'A' && c <= 'Z' ? c + 32 : c;
											};
											return fold(a) == fold(b);
										}) != name.end();
		}
		bool same(ItemTarget const& target, std::string const& id, std::string const& slug)
		{
			if (!id.empty() && (target.id == id || std::ranges::contains(target.recipes, id))) return true;
			return !target.slug.empty() && target.slug == slug;
		}
		bool targets_relic(ItemTarget const& target, service::RelicSelection::Row const& row)
		{
			if (target.id.empty()) return false;
			// Portraits target the family; Inventory can target any of its refinements.
			return row.item == target.id ||
			       std::ranges::contains(row.refinements, target.id, &service::RelicSelection::Refinement::item);
		}
		struct Filters
		{
			Filter const& state;
			bool accept(Facet field, std::optional<bool> known) const
			{
				auto want = state.options[unsigned(field)];
				return !want || want == known;
			}
		};

		void append(std::vector<Card>& cards, Card row)
		{
			row.key = std::hash<std::string>{}(row.id());
			cards.push_back(std::move(row));
		}

		bool priced_for(DesktopState const& data, service::AppraisalScope scope)
		{
			auto& page = data.appraisals.value;
			return page && page->scope == scope && data.arsenal.value && page->arsenal == data.arsenal.value->cursor;
		}

		void apply_value(Card& card, DesktopState const& data, service::AppraisalScope scope)
		{
			if (!priced_for(data, scope)) return;
			auto found = data.estimates.find(card.id());
			if (found == data.estimates.end()) return;
			card.appraisal = found->second;
			card.platinum = card.appraisal->platinum;
			if (card.appraisal->ducats) card.ducats = card.appraisal->ducats;
			if (!card.platinum.value_or(0)) return;
			if (scope == service::AppraisalScope::mastery)
			{
				auto& item = *card.equipment;
				card.ratio = double(item.rank_limit - item.rank) * item.mastery_per_rank / *card.platinum;
			}
			else if (card.ducats) card.ratio = double(*card.ducats) / *card.platinum;
		}

		void inventory_sets(
			std::vector<Card>& cards, Filter const& f, DesktopState const& data, Preferences const& prefs)
		{
			auto& stock = data.arsenal.value;
			if (!stock || !stock->observed || !priced_for(data, service::AppraisalScope::sets)) return;
			Filters filters{f};
			for (auto& item : stock->items)
			{
				Card card;
				card.equipment = {stock, &item};
				apply_value(card, data, service::AppraisalScope::sets);
				if (!card.appraisal || !card.appraisal->sets) continue;
				auto& set = *card.appraisal;
				if (!filters.accept(Facet::complete, *set.sets > 0) ||
					!filters.accept(Facet::duplicates, *set.sets > 1) || !filters.accept(Facet::prime, item.prime) ||
					!filters.accept(Facet::mastered, set.mastered) || !filters.accept(Facet::vaulted, set.vaulted))
					continue;
				bool matched = matches(set.name, f.search) || matches(item.name, f.search);
				unsigned ready = 0;
				for (auto& part : set.components)
				{
					matched |= matches(part.name, f.search);
					ready += part.owned >= part.required;
				}
				if (!matched) continue;
				if (!set.components.empty()) card.completion = double(ready) / set.components.size();
				card.quantity = set.sets;
				card.observed = true;
				card.favorite = prefs.favorite(item.id);
				append(cards, std::move(card));
			}
		}

		void equipment(std::vector<Card>& cards, Progress& progress, Page page, Filter const& f,
			DesktopState const& data, Preferences const& prefs, std::optional<ItemTarget> const& target)
		{
			auto& stock = data.arsenal.value;
			if (!stock) return;
			Filters filters{f};
			bool training = page == Page::mastery;
			for (auto& item : stock->items)
			{
				unsigned category = group(item);
				unsigned track = mastery_group(item);
				bool done = item.rank_limit && item.rank >= item.rank_limit;
				++progress.groups[track].total;
				if (stock->equipment_observed)
				{
					progress.groups[track].mastered += done;
					progress.experience += std::uint64_t(item.rank) * item.mastery_per_rank;
					if (training && !done && prefs.favorite(item.id))
						progress.favored += std::uint64_t(item.rank_limit - item.rank) * item.mastery_per_rank;
				}
				if (training && (!stock->equipment_observed || done)) continue;
				if (f.category && f.category != (training ? track + 1 : category)) continue;
				Card card;
				if (target || !f.search.empty())
				{
					bool relevant = !target || target->id == item.id;
					bool matched = matches(item.name, f.search);
					for (unsigned i = 0; i < item.components.size(); ++i)
					{
						auto& part = item.components[i];
						bool linked = target && (same(*target, part.id, part.slug) ||
													std::ranges::contains(part.recipes, target->id));
						bool named = !f.search.empty() && matches(part.name, f.search);
						relevant |= linked;
						matched |= named;
						if ((linked || named) && i < 32) card.highlighted_parts |= 1u << i;
					}
					if (!relevant || !matched) continue;
				}
				bool star = prefs.favorite(item.id);
				bool favorite = star;
				std::uint64_t available{}, required{};
				bool tradable = false;
				for (auto& part : item.components)
				{
					if (!training && !favorite) favorite = prefs.favorite(part.id);
					required += part.required;
					available += part.allocated;
					if (part.allocated < part.required && part.tradable) tradable = true;
				}
				card.equipment = {stock, &item};
				if (training) apply_value(card, data, service::AppraisalScope::mastery);
				bool ready = item.complete_sets != 0;
				if (training && priced_for(data, service::AppraisalScope::mastery)) tradable = bool(card.appraisal);
				if (training && ((f.method == Method::easy && !item.owned && !(stock->observed && ready)) ||
									(f.method == Method::platinum && !tradable) ||
									(f.method == Method::relics && !item.relic_probability)))
					continue;
				auto evidence = [&](bool value) -> std::optional<bool>
				{
					if (!stock->equipment_observed) return {};
					return value;
				};
				auto rank = stock->profile ? stock->profile->level : std::optional<unsigned>{};
				auto vaulted = page == Page::foundry && !item.prime ? std::nullopt : item.vaulted;
				if (!filters.accept(Facet::prime, item.prime) || !filters.accept(Facet::mastered, evidence(done)) ||
					!filters.accept(Facet::owned, evidence(item.owned)) || !filters.accept(Facet::vaulted, vaulted) ||
					!filters.accept(Facet::favorite, favorite) || !filters.accept(Facet::ingredient, item.ingredient) ||
					!filters.accept(Facet::shards, evidence(item.shards)) ||
					!filters.accept(Facet::incarnon, evidence(item.incarnon)) ||
					!filters.accept(
						Facet::mastery, rank.transform([&](auto level) { return level >= item.mastery; })) ||
					!filters.accept(Facet::ready, stock->observed ? std::optional{ready} : std::nullopt))
					continue;
				card.favorite = star;
				card.observed = stock->observed;
				if (stock->equipment_observed) card.quantity = item.owned;
				if (required) card.completion = double(available) / required;
				card.probability = item.relic_probability;
				append(cards, std::move(card));
			}
		}
	} // namespace

	std::vector<Grade> grades(service::RelicSelection::Row const& row, bool owned_only)
	{
		std::vector<Grade> result;
		result.reserve(row.refinements.size());
		for (auto& entry : row.refinements)
		{
			if (owned_only && !entry.owned) continue;
			auto prior = std::ranges::find(result, entry.grade, &Grade::name);
			if (prior == result.end())
			{
				result.emplace_back(
					entry.grade, entry.owned, entry.platinum, entry.ducats, entry.platinum_gain, entry.ducat_gain);
				continue;
			}
			// Different inventory paths can share a grade. Never quote one
			// path's expected value as the value for the entire group.
			prior->owned += std::min(entry.owned, std::numeric_limits<std::uint64_t>::max() - prior->owned);
			if (prior->platinum != entry.platinum) prior->platinum.reset();
			if (prior->ducats != entry.ducats) prior->ducats.reset();
			if (prior->platinum_gain != entry.platinum_gain) prior->platinum_gain.reset();
			if (prior->ducat_gain != entry.ducat_gain) prior->ducat_gain.reset();
		}
		return result;
	}

	namespace
	{
		bool compare_grades(Card& card, Filter const& f)
		{
			bool only_owned = f.options[unsigned(Facet::owned)] == true;
			auto& row = *card.relic;
			if (f.tier && (f.tier >= tiers.size() ||
							  std::ranges::none_of(row.refinements, [&](auto& grade)
								  { return grade.grade == tiers[f.tier] && (!only_owned || grade.owned); })))
				return false;
			if (f.sort != Sort::platinum && f.sort != Sort::ducats && f.sort != Sort::platinum_gain &&
				f.sort != Sort::ducat_gain)
				return true;
			if (row.refinements.empty()) return true;
			// Compare the same grouped values shown on screen. A hidden Radiant
			// stack must not win a price sort for an owned Intact-only family.
			auto take = [&](auto& best, auto value)
			{
				if (value && (!best || (f.descending ? *value > *best : *value < *best))) best = value;
			};
			card.platinum.reset();
			card.ducats.reset();
			for (auto& grade : grades(row, only_owned))
			{
				take(card.platinum, grade.platinum);
				take(card.ducats, grade.ducats);
				if (f.sort == Sort::platinum_gain) take(card.refinement_gain, grade.platinum_gain);
				if (f.sort == Sort::ducat_gain) take(card.refinement_gain, grade.ducat_gain);
			}
			return true;
		}
	} // namespace

	Catalog project(Page page, Filter const& f, DesktopState const& data, Preferences const& prefs,
		std::optional<ItemTarget> const& target)
	{
		auto rows = std::make_shared<std::vector<Card>>();
		Progress progress;
		Filters filters{f};
		if (page == Page::relics)
		{
			if (auto& source = data.relics.value)
				for (auto& row : source->items)
				{
					if (!filters.accept(
							Facet::owned, source->observed ? std::optional{row.owned != 0} : std::nullopt) ||
						!filters.accept(
							Facet::copies, source->observed ? std::optional{row.owned >= 10} : std::nullopt) ||
						!filters.accept(Facet::parts, row.all_parts) ||
						!filters.accept(Facet::equipment, row.all_equipment) ||
						!filters.accept(Facet::vaulted, row.vaulted))
						continue;
					Card card;
					bool relevant = !target || targets_relic(*target, row);
					bool found = matches(row.name, f.search);
					for (unsigned i = 0; i < row.rewards.size(); ++i)
					{
						auto& reward = row.rewards[i];
						bool linked = target && (same(*target, reward.item, reward.slug) ||
													(!reward.equipment.empty() && reward.equipment == target->id));
						bool named = !f.search.empty() && matches(reward.name, f.search);
						relevant |= linked;
						found |= named;
						if ((linked || named) && i < 32) card.highlighted_rewards |= 1u << i;
						if (i < 32 && (prefs.favorite(reward.item) || prefs.favorite(reward.equipment)))
							card.favorite_rewards |= 1u << i;
					}
					if (!relevant || !found) continue;
					card.favorite =
						card.favorite_rewards || prefs.favorite(row.item) ||
						std::ranges::any_of(row.refinements, [&](auto& grade) { return prefs.favorite(grade.item); });
					if (!filters.accept(Facet::favorite, card.favorite)) continue;
					auto priced = data.valued.find(row.item);
					if (priced != data.valued.end()) card.relic = priced->second;
					else card.relic = {source, &row};
					card.observed = source->observed;
					if (source->observed) card.quantity = row.owned;
					card.platinum = card.relic->platinum;
					card.ducats = row.ducats;
					if (!compare_grades(card, f)) continue;
					append(*rows, std::move(card));
				}
		}
		else if (page == Page::inventory && ranked_tab(f.category))
		{
			auto& source = data.upgrades.value;
			if (source && source->arcanes == (f.category == 3) && data.arsenal.value &&
				source->cursor == data.arsenal.value->upgrades)
				for (auto& row : source->items)
				{
					bool favorite = prefs.favorite(row.item);
					auto equipped = source->loadouts_observed ? std::optional{!row.equipped_in.empty()} : std::nullopt;
					auto maxed = row.rank && row.limit ? std::optional{*row.rank == *row.limit} : std::nullopt;
					if (!filters.accept(Facet::duplicates, row.owned > 1) ||
						!filters.accept(Facet::equipped, equipped) || !filters.accept(Facet::favorite, favorite) ||
						!filters.accept(Facet::maxed, maxed) || !matches(row.name, f.search))
						continue;
					Card card;
					card.upgrade = {source, &row};
					card.quantity = row.owned;
					card.observed = true;
					card.favorite = favorite;
					apply_value(card, data, service::AppraisalScope::upgrades);
					append(*rows, std::move(card));
				}
		}
		else if (page == Page::inventory && f.category == 5)
		{
			inventory_sets(*rows, f, data, prefs);
		}
		else if (page == Page::inventory)
		{
			if (auto& stock = data.arsenal.value; stock && stock->observed)
				for (auto& row : stock->stacks)
				{
					Card card;
					card.stack = {stock, &row};
					apply_value(card, data, service::AppraisalScope::stacks);
					auto& name = card.name();
					auto kind = inventory_group(row);
					if (kind == 4 && name.contains(" Prime ")) kind = 0;
					if (kind != f.category || !filters.accept(Facet::duplicates, row.owned > 1) ||
						!filters.accept(Facet::prime, name.contains(" Prime")) ||
						!filters.accept(Facet::mastered, card.appraisal ? card.appraisal->mastered : std::nullopt) ||
						!filters.accept(Facet::vaulted, card.appraisal ? card.appraisal->vaulted : std::nullopt) ||
						!matches(name, f.search))
						continue;
					card.favorite = prefs.favorite(row.id);
					card.observed = true;
					card.quantity = row.owned;
					append(*rows, std::move(card));
				}
		}
		else equipment(*rows, progress, page, f, data, prefs, target);
		bool favorites_first = page == Page::foundry || (page == Page::relics && f.favorites_first);
		auto sort = page == Page::inventory ? f.ordering(page).sort : f.sort;
		std::ranges::sort(*rows,
			[&](Card const& a, Card const& b)
			{
				if (favorites_first && a.favorite != b.favorite) return a.favorite;
				if (a.relic && favorites_first &&
					std::popcount(a.favorite_rewards) != std::popcount(b.favorite_rewards))
					return std::popcount(a.favorite_rewards) > std::popcount(b.favorite_rewards);
				if (page == Page::mastery && f.method == Method::relics && a.probability != b.probability)
					return a.probability > b.probability;
				if (page == Page::mastery && f.method == Method::platinum && a.ratio != b.ratio)
				{
					if (a.ratio.has_value() != b.ratio.has_value()) return a.ratio.has_value();
					return a.ratio > b.ratio;
				}
				if (page == Page::mastery && f.method == Method::easy)
				{
					if (bool(a.quantity.value_or(0)) != bool(b.quantity.value_or(0))) return a.quantity.value_or(0) > 0;
					auto xp = [](auto& item)
					{
						return (item.rank_limit - item.rank) * item.mastery_per_rank;
					};
					if (xp(*a.equipment) != xp(*b.equipment)) return xp(*a.equipment) > xp(*b.equipment);
				}
				auto before = [&](auto const& x, auto const& y)
				{
					return f.descending ? x > y : x < y;
				};
				if (sort == Sort::amount && a.quantity != b.quantity) return before(a.quantity, b.quantity);
				if (sort == Sort::completion && a.completion != b.completion) return before(a.completion, b.completion);
				auto quoted_first = [&](auto x, auto y)
				{
					if (x.has_value() != y.has_value()) return x.has_value();
					return before(x, y);
				};
				if (sort == Sort::platinum && a.platinum != b.platinum) return quoted_first(a.platinum, b.platinum);
				if (sort == Sort::ducats && a.ducats != b.ducats) return quoted_first(a.ducats, b.ducats);
				if (sort == Sort::ratio && a.ratio != b.ratio) return quoted_first(a.ratio, b.ratio);
				if (sort == Sort::rank && a.upgrade && b.upgrade && a.upgrade->rank != b.upgrade->rank)
					return quoted_first(a.upgrade->rank, b.upgrade->rank);
				if (a.relic && sort == Sort::missing && a.relic->missing_for_mastery != b.relic->missing_for_mastery)
					return quoted_first(a.relic->missing_for_mastery, b.relic->missing_for_mastery);
				if ((sort == Sort::platinum_gain || sort == Sort::ducat_gain) && a.refinement_gain != b.refinement_gain)
					return quoted_first(a.refinement_gain, b.refinement_gain);
				if (a.name() != b.name())
				{
					auto order =
						a.relic ? ::strverscmp(a.name().c_str(), b.name().c_str()) : a.name().compare(b.name());
					return sort == Sort::name ? before(order, 0) : order < 0;
				}
				if (a.upgrade && b.upgrade && a.upgrade->rank != b.upgrade->rank)
					return a.upgrade->rank.value_or(129) < b.upgrade->rank.value_or(129);
				return a.key < b.key;
			});
		return {std::move(rows), progress};
	}
} // namespace retinue::wfgui
