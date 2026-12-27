module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <picosha2.h>

module retinue.poe2.companion.trade;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		constexpr std::pair<std::string_view, std::string_view> locales[]{{"english", ""}, {"french", "/fr"},
			{"german", "/de"}, {"japanese", "/jp"}, {"portuguese", "/br"}, {"russian", "/ru"}, {"spanish", "/es"},
			{"thai", "/th"}, {"turkish", "/tr"}};
		bool segment(std::string_view value)
		{
			if (value.empty() || value == "." || value == "..") return false;
			auto hex = [](char ch) -> int
			{
				if (ch >= '0' && ch <= '9') return ch - '0';
				if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
				if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
				return -1;
			};
			for (std::size_t i = 0; i < value.size(); ++i)
			{
				auto ch = value[i];
				if (ch == '%' && i + 2 < value.size())
				{
					auto h = hex(value[i + 1]), l = hex(value[i + 2]);
					if (h < 0 || l < 0) return false;
					int byte = h * 16 + l;
					if (byte < 32 || byte == 127 || byte == '/' || byte == '\\' || byte == '.') return false;
					i += 2;
				}
				else if (!(ch >= '0' && ch <= '9') && !(ch >= 'A' && ch <= 'Z') && !(ch >= 'a' && ch <= 'z') &&
						 ch != '.' && ch != '~' && ch != '-' && ch != '_')
					return false;
			}
			return true;
		}
		bool enabled(trade::Modifier const& row)
		{
			return !row.id.empty() && row.resolution == "resolved";
		}
		void append(trade::Draft& draft, trade::Filter filter)
		{
			if (draft.groups.empty() || draft.groups.back().mode != "and") draft.groups.push_back({"and", {}, {}});
			draft.groups.back().filters.push_back(std::move(filter));
		}
	} // namespace

	std::optional<Destination> trade_site(std::string_view url, std::string_view language, bool live)
	{
		constexpr std::string_view result = "https://www.pathofexile.com/trade2/";
		constexpr std::string_view site = "https://pathofexile2.com";
		if (url.size() > trade::url_limit) return {};
		if (url.starts_with(result)) url.remove_prefix(result.size());
		else if (url.starts_with(site))
		{
			url.remove_prefix(site.size());
			for (auto [_, prefix] : locales)
			{
				if (url.starts_with(prefix) && url.substr(prefix.size()).starts_with("/trade/"))
				{
					url.remove_prefix(prefix.size() + 7);
					break;
				}
			}
		}
		else return {};
		bool search = url.starts_with("search/poe2/");
		if (!search && (live || !url.starts_with("exchange/poe2/"))) return {};
		auto path = url.substr(search ? 12 : 14);
		auto split = path.find('/');
		if (split == path.npos || !segment(path.substr(0, split)) || !segment(path.substr(split + 1))) return {};
		Destination out{std::string(site), {}};
		for (auto [key, prefix] : locales)
			if (language == key) out.url += prefix;
		out.url += "/trade/";
		out.url += url;
		if (out.url.size() + (live ? 5 : 0) > trade::url_limit) return {};
		if (live)
		{
			out.url += "/live";
			out.key = picosha2::hash256_hex_string(path.begin(), path.end());
		}
		return out;
	}

	std::string_view opposite_condition(std::string_view name)
	{
		if (name == "Unidentified") return "Identified";
		if (name == "Cultivated Vaal Unique") return "Not Cultivated Vaal Unique";
		if (name == "Not Cultivated Vaal Unique") return "Cultivated Vaal Unique";
		return {};
	}

	void Trade::submit(Interest i, Operation op)
	{
		slots_[unsigned(i)] = {++serial_, std::move(op)};
	}
	void Trade::cancel(Interest i)
	{
		slots_[unsigned(i)] = {};
	}

	void Trade::close()
	{
		++draft_revision;
		comparison_dirty_ = false;
		live_.reset();
		replay_.reset();
		live_result.reset();
		for (auto& slot : slots_) slot = {};
		comparison_ = {};
		book = {};
		results.reset();
		staging_.reset();
		catalog.reset();
		item.reset();
		options.clear();
		stat_info.clear();
		active_group = option_row = 0;
		adding_group = false;
		estimates.clear();
		prices.clear();
		draft = {};
		cancel_transfer();
		item_text_.clear();
		message.clear();
		result_error.clear();
		profile.reset();
		picker = Picker::none;
		expanded = exchange = stale = false;
		mod_display = ModDisplay::compact;
		expanded_estimate = details_requested_ = false;
	}

	void Trade::inspect(std::string text, bool evaluate, Settings const& settings)
	{
		close();
		item_text_ = std::move(text);
		options_ = settings;
		if (settings.profiles.show_hidden) mod_display = ModDisplay::expanded;
		evaluating_ = evaluate;
		submit(Interest::item,
			trade::Inspect{item_text_, evaluate, false, false, settings.league, settings.profiles.recipes()});
	}

	void Trade::restore(Saved const& entry, std::string league, Settings const& settings, SearchMode mode, Time now)
	{
		if (!entry.draft) return;
		auto input = *entry.draft;
		input.league = std::move(league);
		LiveSearch alert{entry.name, entry.color};
		if (input.copied_item.empty())
		{
			reset(std::move(input));
			if (mode == SearchMode::run) search(now);
			if (mode == SearchMode::live && !exchange) search(now, false, false, std::move(alert));
			return;
		}
		// The saved item is local player input. Refresh its identities without
		// letting today's default profile overwrite the saved bounds.
		close();
		options_ = settings;
		evaluating_ = true;
		if (settings.profiles.show_hidden) mod_display = ModDisplay::expanded;
		draft = std::move(input);
		item_text_ = draft.copied_item;
		replay_.emplace(mode, std::move(alert), entry.item);
		submit(Interest::item, trade::Inspect{item_text_, true, false, true, draft.league, profiles().recipes()});
	}

	void Trade::reset(trade::Draft input)
	{
		close();
		draft = std::move(input);
		exchange = !draft.want.empty();
		if (exchange)
		{
			trade::Catalog lookup{"currencies", {}, 0, 0, draft.league};
			lookup.ids = draft.have;
			lookup.ids.insert(lookup.ids.end(), draft.want.begin(), draft.want.end());
			submit(Interest::metadata, std::move(lookup));
		}
		else if (draft.copied_item.empty() && !draft.groups.empty())
		{
			trade::Catalog lookup{"stats", {}, 0, 0, draft.league};
			for (auto& group : draft.groups)
				for (auto& stat : group.filters)
					if (!std::ranges::contains(lookup.ids, stat.id)) lookup.ids.push_back(stat.id);
			if (!lookup.ids.empty()) submit(Interest::metadata, std::move(lookup));
		}
	}

	trade::Choice const* Trade::definition(std::string_view id) const
	{
		auto found = std::ranges::find(stat_info, id, &trade::Choice::id);
		return found == stat_info.end() ? nullptr : &*found;
	}

	unsigned Trade::stat_count() const
	{
		unsigned count{};
		for (auto& group : draft.groups) count += group.filters.size();
		return count;
	}

	void Trade::changed()
	{
		++draft_revision;
		cancel(Interest::restore);
		comparison_dirty_ = true;
		live_.reset();
		live_result.reset();
		cancel(Interest::search);
		cancel(Interest::page);
		cancel(Interest::rates);
		comparison_ = {};
		book = {};
		cancel(Interest::listing_stats);
		cancel(Interest::link);
		staging_.reset();
		results.reset();
		expanded = false;
		link.clear();
		message.clear();
		result_error.clear();
	}

	void Trade::reconcile_comparison(bool valid)
	{
		// Some edits retire results before writing the new bound or modifier.
		// Snapshot the settled draft once, after dispatch, not in changed().
		if (!std::exchange(comparison_dirty_, false) || !valid || !item || draft.copied_item.empty() ||
			!item->unavailable.empty() || choosing_variant() || !message.empty() || fetching())
			return;
		submit(Interest::restore, trade::Restore{draft});
	}

	namespace
	{
		bool append_listing_group(
			Trade& owner, std::vector<std::string> const& ids, std::vector<trade::Choice> const& catalog)
		{
			// Resolve every ID before retiring the clicked result or changing the draft.
			trade::Group group{"and", {}, {}};
			for (auto& id : ids)
			{
				auto entry = std::ranges::find(catalog, id, &trade::Choice::id);
				if (entry == catalog.end()) return false;
				group.filters.push_back({id, {}, entry->options.empty() ? "" : entry->options.front().id, false});
			}
			owner.changed();
			owner.active_group = owner.draft.groups.size();
			owner.draft.groups.push_back(std::move(group));
			return true;
		}
	} // namespace

	void Trade::add_listing_stats(unsigned index)
	{
		if (!results || results->stale || index >= results->listings.size() || fetching() ||
			busy(Interest::listing_stats) || exchange || item || picker != Picker::none)
			return;
		auto& ids = results->listings[index].stat_ids;
		if (ids.empty()) return;
		if (draft.groups.size() >= 32 || stat_count() + ids.size() > 160)
		{
			message = "Stat limit reached";
			return;
		}
		message.clear();
		if (append_listing_group(*this, ids, stat_info)) return;
		submit(Interest::listing_stats, trade::Catalog{"stats", {}, 0, 0, draft.league, ids});
	}

	trade::Filter* Trade::filter(std::string_view id)
	{
		for (auto& group : draft.groups)
			for (auto& f : group.filters)
				if (f.id == id) return &f;
		return nullptr;
	}

	bool ModDisclosure::include(trade::Modifier const& row, bool selected)
	{
		// Exact/explicit alternatives are one visible line, not an extra hidden
		// contribution. A selected filter pins both the line and its identity.
		if (selected) return true;
		if (!row.explicit_id.empty())
		{
			if (exact.empty()) exact = row.section;
			else if (exact != row.section) exact = "mixed";
			return true;
		}
		if (row.merged_into.empty()) return true;
		if (row.resolution == "unrevealed") return false;
		++hidden;
		return mode != ModDisplay::compact;
	}

	std::optional<ModDisplay> ModDisclosure::next() const
	{
		if (hidden && mode == ModDisplay::compact) return ModDisplay::expanded;
		if (!exact.empty() && mode != ModDisplay::exact) return ModDisplay::exact;
		if (hidden || !exact.empty()) return ModDisplay::compact;
		return {};
	}

	std::string ModDisclosure::label() const
	{
		auto target = next();
		if (!target) return {};
		if (*target == ModDisplay::expanded)
			return "Show " + std::to_string(hidden) + (hidden == 1 ? " Hidden Mod" : " Hidden Mods");
		if (*target == ModDisplay::compact) return hidden ? "Hide Extra Mods" : "Show as Explicit";
		if (exact == "desecrated") return "Show Desecrated Mods";
		if (exact == "crafted") return "Show Crafted Mods";
		if (exact == "fractured") return "Show Fractured Mods";
		return "Show Exact Mod Types";
	}

	std::string const& Trade::filter_id(trade::Modifier const& row) const
	{
		if (row.explicit_id.empty()) return row.id;
		// Changing visibility must not silently change an active query.
		for (auto& group : draft.groups)
			for (auto& f : group.filters)
				if (!f.disabled && (f.id == row.id || f.id == row.explicit_id))
					return f.id == row.id ? row.id : row.explicit_id;
		return mod_display == ModDisplay::exact ? row.id : row.explicit_id;
	}

	void Trade::select(unsigned index)
	{
		if (!item || index >= item->modifiers.size() || exchange) return;
		auto& row = item->modifiers[index];
		if (!enabled(row)) return;
		changed();
		auto& id = filter_id(row);
		if (auto* current = filter(id)) current->disabled = !current->disabled;
		else if (auto* other = row.explicit_id.empty() ? nullptr : filter(id == row.id ? row.explicit_id : row.id))
		{
			// Both identities share a single editor. Keep its manually edited
			// bounds when a disabled line is re-enabled under the other type.
			other->id = id;
			other->disabled = false;
		}
		else append(draft, {id, bounds(row), {}, false});
	}

	trade::Bounds Trade::bounds(trade::Modifier const& row) const
	{
		if (profile && profile->kind == Profile::broad) return row.fuzzy;
		if (profile && profile->kind == Profile::custom)
			for (auto& p : row.presets)
				if (p.id == profile->id) return p.bounds;
		return row.all_mods;
	}

	bool Trade::supports(Rule const& rule) const
	{
		if (!item || exchange) return false;
		if (!rule.custom()) return true;
		return std::ranges::any_of(item->modifiers,
			[&](auto& row) { return std::ranges::contains(row.presets, rule.key.id, &trade::Modifier::Preset::id); });
	}

	bool Trade::available(Rule const& rule) const
	{
		return supports(rule) && (profile == rule.key || rule.applies[Profiles::category(item->profile)] ||
									 (rule.key.kind == Profile::exact && item->offer_exact));
	}

	void Trade::copy_selection(bool broaden)
	{
		trade::Filter* weakest = nullptr;
		unsigned first = 0, last = 0;
		for (auto& row : item->modifiers)
		{
			if (!enabled(row)) continue;
			auto& id = filter_id(row);
			auto* current = filter(id);
			if (!current && !row.explicit_id.empty()) current = filter(id == row.id ? row.explicit_id : row.id);
			if (!current) continue;
			current->bounds = bounds(row);
			if (!broaden || current->disabled || !row.broad_rank) continue;
			if (!first || row.broad_rank < first) first = row.broad_rank;
			if (row.broad_rank > last)
			{
				last = row.broad_rank;
				weakest = current;
			}
		}
		if (last > first) weakest->disabled = true;
	}

	void Trade::preset(ProfileId selected, Settings const& settings)
	{
		if (!item || exchange) return;
		auto [which, id] = selected;
		if (which == Profile::broad && profile == selected) return;
		changed();
		profile = selected;
		auto* rule = profiles().find(selected);
		// A profile rebuilds the request. Copy profiles carry selections, not popup filters.
		auto next = settings.fresh_search(Panel::evaluate);
		next.copied_item = std::move(draft.copied_item);
		next.league = std::move(draft.league);
		next.name = std::move(draft.name);
		if (rule && rule->copy) next.groups = std::move(draft.groups);
		draft = std::move(next);
		for (auto& flag : item->conditions)
			if (flag != "Unmodifiable" && flag != "Fractured Item") draft.conditions.push_back(flag);
		draft.omit_base = which != Profile::base && !item->base_required && !item->category.empty();
		auto unidentified = item->rarity == "Unique" && std::ranges::contains(item->conditions, "Unidentified");
		if ((which == Profile::base || unidentified) && item->level) draft.level.min = item->level;
		if (rule && rule->copy)
		{
			copy_selection(which == Profile::broad);
			return;
		}
		for (auto& row : item->modifiers)
		{
			auto& key = which == Profile::exact || which == Profile::base ? row.id : filter_id(row);
			if (!enabled(row) || filter(key)) continue;
			bool include = row.selected;
			if (which == Profile::base) include = row.baseline;
			if (which == Profile::exact) include = row.exact;
			if (which == Profile::custom)
			{
				auto it = std::ranges::find(row.presets, id, &trade::Modifier::Preset::id);
				include = it != row.presets.end() && it->enabled;
			}
			if (include) append(draft, {key, bounds(row), {}, false});
		}
	}

	void Trade::inspected(trade::Reply reply, bool detail)
	{
		if (!reply.item) return;
		item = std::move(reply.item);
		if (detail) return;
		if (item->ranking == "loading")
		{
			if (reply.status.empty())
				submit(Interest::detail,
					trade::Inspect{item_text_, evaluating_, false, true, reply.league, profiles().recipes()});
			else item->ranking = "unavailable";
		}
		if (!evaluating_)
		{
			message = std::move(reply.status);
			return;
		}
		options = std::move(reply.choices);
		draft.copied_item = item_text_;
		draft.league = reply.league;
		exchange = !item->instrument.empty();
		if (exchange)
		{
			draft.sort = "price";
			draft.status = "online";
			draft.currency = item->instrument == "exalted" ? "divine" : "exalted";
			for (auto& row : item->modifiers)
				if (row.id == "property.stock") draft.stock.min = row.value;
		}
		else
		{
			auto category = Profiles::category(item->profile);
			auto applies = [&](Rule const& rule)
			{
				return rule.applies[category] && supports(rule);
			};
			auto* rule = profiles().find(profiles().defaults[category]);
			if (!rule || !applies(*rule))
			{
				auto fallback = std::ranges::find_if(profiles().rules, applies);
				rule = fallback == profiles().rules.end() ? nullptr : &*fallback;
			}
			if (!rule || rule->copy)
			{
				preset(Profile::quick);
				if (rule)
				{
					// A copied default has no previous user selection to relax.
					profile = rule->key;
					copy_selection(false);
				}
			}
			else preset(rule->key.kind, rule->key.id);
		}
		if (!reply.status.empty())
		{
			message = std::move(reply.status);
			return;
		}
		predict();
	}

	bool Trade::choosing_variant() const
	{
		return item && item->name.empty() && !item->variants.empty() && draft.name.empty();
	}

	std::string const& Trade::item_name() const
	{
		return item && !item->name.empty() ? item->name : draft.name;
	}

	bool Trade::choose_variant(unsigned index, Time now)
	{
		if (!choosing_variant() || index >= item->variants.size()) return false;
		// A delayed ranking reply replaces the inspected item, not the user's choice.
		++draft_revision;
		draft.name = item->variants[index];
		if (message.empty()) search(now, false, true);
		return true;
	}

	void Trade::toggle_estimate()
	{
		if (estimates.empty() || exchange) return;
		expanded_estimate = !expanded_estimate;
		if (details_requested_) return;
		details_requested_ = true;
		submit(Interest::factors, trade::Estimate{draft.league, item_text_, true});
	}

	void Trade::apply_suggestions()
	{
		if (!item || estimates.empty() || exchange) return;
		auto& ids = estimates.front().suggested;
		for (unsigned i = 0; i < item->modifiers.size(); ++i)
		{
			auto& row = item->modifiers[i];
			if (!enabled(row) || !std::ranges::contains(ids, row.id)) continue;
			if (auto* f = filter(filter_id(row)); !f || f->disabled) select(i);
		}
	}

	void Trade::predict()
	{
		if (!item || !evaluating_) return;
		if (exchange) submit(Interest::prices, trade::Prices{draft.league, draft.currency, {item->instrument}, false});
		else if (item->prediction_available) submit(Interest::estimate, trade::Estimate{draft.league, item_text_});
	}

	void Trade::pick(Picker kind, std::string filter, unsigned offset)
	{
		cancel(Interest::listing_stats);
		cancel(Interest::catalog);
		picker = kind;
		needle = std::move(filter);
		catalog.reset();
		std::string section;
		switch (kind)
		{
		case Picker::none: adding_group = false; return;
		case Picker::status:
			if (exchange)
			{
				catalog.emplace();
				catalog->choices = {
					{"online", "Online", "status", {}, false, {}}, {"any", "Any status", "status", {}, false, {}}};
				return;
			}
			section = "options";
			break;
		case Picker::condition:
		{
			if (!item || option_row >= item->conditions.size())
			{
				picker = Picker::none;
				return;
			}
			auto& flag = item->conditions[option_row];
			auto opposite = opposite_condition(flag);
			if (opposite.empty())
			{
				picker = Picker::none;
				return;
			}
			catalog.emplace();
			catalog->choices = {{flag, "Yes", {}, {}, false, {}}, {std::string(opposite), "No", {}, {}, false, {}}};
			return;
		}
		case Picker::group_mode:
		{
			catalog.emplace();
			if (active_group >= draft.groups.size()) return;
			auto& group = draft.groups[active_group];
			for (std::string id : {"and", "not", "if", "count", "mercenary"})
			{
				if (id == "mercenary" &&
					std::ranges::any_of(group.filters, [](auto& row) { return !row.id.starts_with("mercenary."); }))
					continue;
				auto label = id;
				label.front() -= 'a' - 'A';
				catalog->choices.push_back({id, label, {}, {}, false, {}});
			}
			return;
		}
		case Picker::stat_option:
		{
			catalog.emplace();
			if (active_group >= draft.groups.size()) return;
			auto& group = draft.groups[active_group];
			if (option_row >= group.filters.size()) return;
			if (auto* info = definition(group.filters[option_row].id))
				for (auto& o : info->options) catalog->choices.push_back({o.id, o.label, {}, {}, false, {}});
			return;
		}
		case Picker::league: section = "leagues"; break;
		case Picker::base: section = "items"; break;
		case Picker::stat: section = "stats"; break;
		case Picker::have:
		case Picker::want: section = "currencies"; break;
		default: section = "options"; break;
		}
		if (kind == Picker::currency && exchange) section = "currencies";
		std::string group = kind == Picker::status   ? "status" :
		                    kind == Picker::rarity   ? "rarity" :
		                    kind == Picker::indexed  ? "indexed" :
		                    kind == Picker::currency ? "currency" :
		                                               "league";
		if (!options.empty() && (section == "options" || section == "leagues") && needle.empty())
		{
			catalog.emplace();
			for (auto& row : options)
				if (row.group == group) catalog->choices.push_back(row);
			if (!catalog->choices.empty()) return;
			catalog.reset();
		}
		submit(Interest::catalog, trade::Catalog{section, needle, offset, section == "options" ? 200u : 60u,
									  kind == Picker::league ? std::string{} : draft.league});
	}

	bool Trade::opposite_currency(std::string_view id) const
	{
		return currency_side() && std::ranges::contains(side(picker == Picker::have ? Picker::want : Picker::have), id);
	}

	void Trade::clear_side()
	{
		if (!currency_side() || side(picker).empty()) return;
		changed();
		if (picker == Picker::want)
		{
			draft.want.clear();
			draft.ungrouped = true;
		}
		else draft.have.clear();
	}

	void Trade::choose(unsigned n)
	{
		if (!catalog || n >= catalog->choices.size()) return;
		auto& row = catalog->choices[n];
		if (currency_side())
		{
			auto& selected = picker == Picker::want ? draft.want : draft.have;
			if (opposite_currency(row.id)) return;
			if (!std::erase(selected, row.id))
			{
				if (selected.size() >= trade::exchange_side_limit)
				{
					message = "Choose up to " + std::to_string(trade::exchange_side_limit) + " currencies";
					return;
				}
				selected.push_back(row.id);
				if (!std::ranges::contains(options, row.id, &trade::Choice::id)) options.push_back(row);
			}
			if (picker == Picker::want) draft.ungrouped = selected.size() <= 1;
			changed();
			return;
		}
		if (picker == Picker::stat)
		{
			if (stat_count() >= 160 || (adding_group && draft.groups.size() >= 32))
			{
				message = "Stat limit reached";
				return;
			}
			if (!adding_group && active_group < draft.groups.size())
			{
				auto& group = draft.groups[active_group];
				if (std::ranges::find(group.filters, row.id, &trade::Filter::id) != group.filters.end())
				{
					message = "Already in this group";
					return;
				}
				if (group.mode == "mercenary" && !row.id.starts_with("mercenary."))
				{
					message = "Choose a Mercenary stat";
					return;
				}
			}
		}
		bool result_filter = picker == Picker::currency || picker == Picker::indexed || picker == Picker::status;
		if (!exchange && (result_filter || picker == Picker::rarity || picker == Picker::condition))
		{
			draft.sort = "price";
			draft.descending = false;
		}
		if (!results || !result_filter) changed();
		else
		{
			++draft_revision;
			results->stale = true;
		}
		switch (picker)
		{
		case Picker::league:
			draft.league = row.id;
			cancel(Interest::estimate);
			cancel(Interest::factors);
			expanded_estimate = details_requested_ = false;
			cancel(Interest::prices);
			estimates.clear();
			prices.clear();
			break;
		case Picker::status: draft.status = row.id; break;
		case Picker::currency:
			if (exchange && draft.currency != row.id)
			{
				prices.clear();
				if (!std::ranges::contains(options, row.id, &trade::Choice::id)) options.push_back(row);
			}
			draft.currency = row.id;
			break;
		case Picker::indexed: draft.indexed = row.id; break;
		case Picker::rarity:
			// Empty inherits the copied item's rarity, but means unrestricted in a finder.
			draft.rarity = item && row.id.empty() ? "any" : row.id;
			break;
		case Picker::condition:
			if (item && option_row < item->conditions.size())
			{
				auto& flag = item->conditions[option_row];
				std::erase(draft.conditions, flag);
				std::erase(draft.conditions, opposite_condition(flag));
				draft.conditions.push_back(row.id);
			}
			break;
		case Picker::base:
			draft.base = row.id;
			draft.name = row.label;
			break;
		case Picker::group_mode:
			if (active_group < draft.groups.size())
			{
				auto& group = draft.groups[active_group];
				if (group.mode != row.id)
				{
					group.mode = row.id;
					group.count = row.id == "count" ? trade::Bounds{1, {}} : trade::Bounds{};
				}
			}
			break;
		case Picker::stat_option:
			if (active_group < draft.groups.size() && option_row < draft.groups[active_group].filters.size())
				draft.groups[active_group].filters[option_row].option = row.id;
			break;
		case Picker::stat:
			if (adding_group || draft.groups.empty())
			{
				active_group = draft.groups.size();
				draft.groups.push_back({"and", {}, {}});
			}
			if (active_group < draft.groups.size())
			{
				auto& filters = draft.groups[active_group].filters;
				filters.push_back({row.id, {}, row.options.empty() ? "" : row.options.front().id, false});
				if (!definition(row.id)) stat_info.push_back(row);
			}
			break;
		default: break;
		}
		if (picker == Picker::league || (exchange && picker == Picker::currency)) predict();
		pick(Picker::none);
	}

	void Trade::search(Time now, bool refresh, bool automatic, std::optional<LiveSearch> live)
	{
		if (budget_->retry_at() > now || busy(Interest::item) || choosing_variant()) return;
		if (!draft.copied_item.empty() && !item) return;
		if (exchange && !item && (draft.have.empty() || draft.want.empty()))
		{
			message = "Choose currencies for both sides";
			return;
		}
		if (item && !item->unavailable.empty())
		{
			message = item->unavailable;
			return;
		}
		comparison_dirty_ = false;
		cancel(Interest::restore);
		cancel(Interest::page);
		cancel(Interest::listing_stats);
		staging_.reset();
		message.clear();
		result_error.clear();
		expanded = true;
		live_ = std::move(live);
		live_result.reset();
		submit(Interest::search, trade::Search{draft, refresh, automatic});
	}

	void Trade::sort(std::string key, Time now)
	{
		if (exchange)
		{
			if (!results || !book.sortable || (key != "price" && key != "stock")) return;
			++draft_revision;
			draft.descending = draft.sort == key ? !draft.descending : key == "stock";
			draft.sort = std::move(key);
			book.arrange(*results, draft, item.has_value());
			return;
		}
		if (budget_->retry_at() > now) return;
		++draft_revision;
		if (results) results->stale = true;
		draft.descending = draft.sort == key ? !draft.descending : key != "price";
		draft.sort = std::move(key);
		search(now);
	}

	void Trade::page(trade::Reply const& table)
	{
		if (!table.next || !table.handle) return;
		submit(Interest::page, trade::Page{table.handle, *table.next});
	}

	Time Trade::not_before(Interest i) const
	{
		// The first fetch has a separate allowance from its search. A later
		// page waits on the latest report, including those from a peer panel.
		auto& request = interest(i).request;
		if (i == Interest::page && request && std::get<trade::Page>(*request).offset) return budget_->retry_at();
		return {};
	}

	void Trade::result_failed(std::string reason)
	{
		staging_.reset();
		expanded = results.has_value();
		if (results) result_error = std::move(reason);
		else message = std::move(reason);
	}
	bool Trade::visible_rows(double end, bool scrolled, bool fits)
	{
		if (!expanded || !results || !results->handle || !results->next || results->stale || picker != Picker::none ||
			fetching() || busy(Interest::listing_stats) || !message.empty() || !result_error.empty())
			return false;
		// The reference prefetches at half visibility of the third-last row.
		auto count = results->listings.size();
		if (end < count - 2.5 || (count >= 20 && !scrolled && !fits)) return false;
		page(*results);
		return true;
	}

	void Trade::publish(trade::Reply reply, Order order)
	{
		cancel(Interest::rates);
		comparison_ = {};
		comparison_.order = order;
		results = std::move(reply);
		++publication;
		if (exchange) book.load(*results, draft, item.has_value());
		else compare_listings();
	}

	void Trade::compare_listings()
	{
		if (exchange || results->stale || results->league.empty()) return;
		// Keep the server's indices as identities. Only the grid projection changes.
		struct Count
		{
			unsigned n{}, first{};
		};
		std::map<std::string, Count> counts;
		auto& rows = results->listings;
		for (unsigned i = 0; i < rows.size(); ++i)
		{
			auto& count = counts[rows[i].currency];
			if (!count.n++) count.first = i;
		}
		auto& c = comparison_;
		if (counts.size() < 2 || counts.size() > 128 || counts.contains(""))
		{
			cancel(Interest::rates);
			auto order = c.order;
			c = {};
			c.order = order;
			return;
		}
		std::vector<std::string> ids;
		Count best;
		for (auto& [id, count] : counts)
		{
			ids.push_back(id);
			if (count.n > best.n || (count.n == best.n && count.first < best.first))
			{
				best = count;
				c.common = id;
			}
		}
		if (ids != c.currencies)
		{
			c.currencies = ids;
			c.rates.clear();
			submit(Interest::rates, trade::Prices{results->league, "exalted", std::move(ids), true});
		}
		rank_listings();
	}

	void Trade::rank_listings()
	{
		auto& c = comparison_;
		c.indices.reset();
		c.equivalents.clear();
		if (c.rates.empty()) return;
		auto factor = [&](std::string const& id)
		{
			auto it = std::ranges::find(c.rates, id, &trade::Reply::Rate::id);
			return it != c.rates.end() && std::isfinite(it->factor) && it->factor > 0 ? it->factor : 0.;
		};
		// Compare using the same base for every page, but quote hover values in
		// the most common currency. A missing rate must not sort as a free item.
		auto denominator = factor(c.common);
		std::vector<double> values;
		values.reserve(results->listings.size());
		bool complete = true;
		for (auto& row : results->listings)
		{
			auto value = row.amount * factor(row.currency);
			complete &= std::isfinite(value) && value > 0;
			values.push_back(value);
			c.equivalents.push_back(denominator && row.currency != c.common ? value / denominator : 0.);
		}
		if (!complete || c.order == Order::provider) return;
		auto indices = std::make_shared<std::vector<unsigned>>(values.size());
		std::iota(indices->begin(), indices->end(), 0);
		std::ranges::sort(*indices,
			[&](unsigned a, unsigned b)
			{
				if (values[a] == values[b]) return a < b;
				return c.order == Order::descending ? values[a] > values[b] : values[a] < values[b];
			});
		c.indices = std::move(indices);
	}

	std::shared_ptr<std::vector<unsigned> const> Trade::listing_order() const
	{
		if (comparison_.indices) return comparison_.indices;
		auto indices = std::make_shared<std::vector<unsigned>>(results ? results->listings.size() : 0);
		std::iota(indices->begin(), indices->end(), 0);
		return indices;
	}

	std::optional<Equivalent> Trade::equivalent(unsigned index) const
	{
		if (index >= comparison_.equivalents.size()) return {};
		auto value = comparison_.equivalents[index];
		if (!std::isfinite(value) || value <= 0) return {};
		return Equivalent{comparison_.common, value};
	}

	void Trade::cancel_transfer()
	{
		cancel(Interest::link);
		cancel(Interest::share);
		imported.reset();
		link.clear();
		clipboard.clear();
		preview.clear();
		transfer_message.clear();
	}
	void Trade::receive(std::string text)
	{
		cancel_transfer();
		if (text.starts_with("https://")) submit(Interest::link, trade::Link{std::move(text)});
		else submit(Interest::share, trade::Import{std::move(text)});
	}
	void Trade::share(trade::Collection tree)
	{
		submit(Interest::share, trade::Export{std::move(tree)});
	}
	void Trade::url()
	{
		submit(Interest::link, trade::Link{draft});
	}

	namespace
	{
		std::string restore_error(
			trade::Draft const& draft, trade::Item const& item, std::optional<SavedItem> const& expected)
		{
			if (!item.unavailable.empty()) return item.unavailable;
			if (expected)
			{
				// The flat format grouped Meta Skill Gems under Active Skill Gems.
				bool legacy_meta =
					expected->legacy_gem && expected->category == "gem.activegem" && item.category == "gem.metagem";
				if (expected->base != item.base || expected->instrument != item.instrument ||
					(expected->legacy_gem && item.rarity != "Gem") ||
					(!legacy_meta && expected->category != item.category))
					return "Saved item no longer matches the trade catalog";
			}
			if (draft.name.empty() && item.name.empty() && !item.variants.empty())
				return "Saved item now requires a variant";
			if (!draft.name.empty() && draft.name != item.name && !std::ranges::contains(item.variants, draft.name))
				return "Saved item variant is no longer available";
			if (item.base_required && draft.omit_base) return "Saved search now requires an item base";
			if ((draft.level.min || draft.level.max) && !item.level) return "Saved item level is unavailable";
			for (auto& condition : draft.conditions)
			{
				if (!std::ranges::any_of(item.conditions,
						[&](auto& flag) { return condition == flag || opposite_condition(flag) == condition; }))
					return "Saved item condition is no longer available";
			}
			for (auto& group : draft.groups)
				for (auto& filter : group.filters)
				{
					if (filter.disabled) continue;
					auto count = std::ranges::count_if(item.modifiers, [&](auto& mod)
						{ return enabled(mod) && (mod.id == filter.id || mod.explicit_id == filter.id); });
					if (count != 1)
						return count ? "Saved modifier is ambiguous" : "Saved modifier is no longer available";
				}
			return {};
		}
	} // namespace

	void Trade::deliver(Interest i, trade::Reply reply, Time now)
	{
		auto& slot = slots_[unsigned(i)];
		if (!slot.request || slot.revision != reply.revision) return;
		auto request = std::move(*slot.request);
		cancel(i);
		budget_->observe(reply, now);
		if (i == Interest::restore &&
			(!reply.status.empty() || !reply.handle || (reply.next && reply.listings.empty())))
			return;
		if (i == Interest::item && replay_)
		{
			auto replay = std::move(*replay_);
			replay_.reset();
			if (!reply.status.empty() || !reply.item)
			{
				message = reply.status.empty() ? "Saved item unavailable" : reply.status;
				return;
			}
			message = restore_error(draft, *reply.item, replay.expected);
			if (!message.empty()) return;
			item = std::move(reply.item);
			options = std::move(reply.choices);
			exchange = !item->instrument.empty();
			if (!reply.league.empty()) draft.league = reply.league;
			if (replay.expected && replay.expected->profile)
			{
				auto* rule = profiles().find(*replay.expected->profile);
				if (rule && supports(*rule)) profile = rule->key;
			}
			predict();
			if (replay.mode == SearchMode::run) search(now);
			if (replay.mode == SearchMode::live)
			{
				if (exchange) message = "Live search is unavailable for currency exchange";
				else search(now, false, false, std::move(replay.alert));
			}
			return;
		}
		if (i == Interest::rates)
		{
			if (results && reply.status.empty() && !reply.stale && reply.league == results->league)
			{
				comparison_.rates = std::move(reply.rates);
				rank_listings();
			}
			return;
		}
		if (i == Interest::search && live_)
		{
			// The extension watches the server-issued result, not an encoded draft.
			if (reply.status.empty() && !reply.search_id.empty() && reply.url.ends_with("/" + reply.search_id))
				live_result.emplace(std::move(*live_), reply.url);
			else if (reply.status.empty()) message = "No live search result";
			live_.reset();
		}

		if (i == Interest::item && !reply.item && reply.status.empty()) reply.status = "invalid_response";
		if (i == Interest::detail && (!reply.status.empty() || !reply.item || reply.item->ranking == "loading"))
		{
			if (item && item->ranking == "loading") item->ranking = "unavailable";
			return;
		}
		if (!reply.status.empty() && !(i == Interest::item && reply.item))
		{
			if (i == Interest::search || i == Interest::page) return result_failed(std::move(reply.status));
			if (i == Interest::link || i == Interest::share) transfer_message = reply.status;
			else if (i != Interest::metadata && i != Interest::estimate && i != Interest::factors &&
					 i != Interest::prices)
				message = reply.status;
			return;
		}
		switch (i)
		{
		case Interest::detail:
		case Interest::item:
		{
			auto automatic =
				i == Interest::item && evaluating_ && reply.item && reply.item->automatic && reply.status.empty();
			inspected(std::move(reply), i == Interest::detail);
			if (i == Interest::item && evaluating_) comparison_dirty_ = true;
			if (automatic) search(now, false, true);
			if (i == Interest::item) reconcile_comparison(evaluating_);
			break;
		}
		case Interest::factors:
			if (!estimates.empty() && !reply.prices.empty())
			{
				estimates.front().suggested = std::move(reply.prices.front().suggested);
				estimates.front().lowering = std::move(reply.prices.front().lowering);
			}
			break;
		case Interest::estimate: estimates = std::move(reply.prices); break;
		case Interest::prices:
			prices = std::move(reply.prices);
			stale = reply.stale;
			break;
		case Interest::restore:
		case Interest::search:
		{
			bool restored = i == Interest::restore;
			auto& query = restored ? std::get<trade::Restore>(request).draft : std::get<trade::Search>(request).draft;
			staging_order_ = !query.sort.empty() && query.sort != "price" ? Order::provider :
			                 query.descending                             ? Order::descending :
			                                                                Order::ascending;
			if (restored) expanded = true;
			if (reply.handle && reply.next && reply.listings.empty())
			{
				staging_ = std::move(reply);
				page(*staging_);
			}
			else publish(std::move(reply), staging_order_);
			break;
		}
		case Interest::page:
		{
			auto& target = staging_ ? staging_ : results;
			auto offset = std::get<trade::Page>(request).offset;
			if (!target || !target->handle || reply.handle != target->handle || reply.search_id != target->search_id ||
				offset != target->next || (reply.next && *reply.next <= offset))
			{
				return result_failed("invalid_response");
			}
			target->next = reply.next;
			for (auto& row : reply.listings)
			{
				if (!row.id.empty() && std::ranges::contains(target->listings, row.id, &trade::Listing::id)) continue;
				target->listings.push_back(std::move(row));
			}
			// A page can be empty when listings disappeared between search and fetch.
			if (target->listings.empty() && target->next)
			{
				page(*target);
				break;
			}
			if (staging_)
			{
				publish(std::move(*staging_), staging_order_);
				staging_.reset();
			}
			else compare_listings();
			break;
		}
		case Interest::metadata:
			if (std::get<trade::Catalog>(request).section == "currencies")
			{
				for (auto& entry : reply.choices)
					if (!std::ranges::contains(options, entry.id, &trade::Choice::id))
						options.push_back(std::move(entry));
				break;
			}
			for (auto& entry : reply.choices)
				if (!definition(entry.id) && filter(entry.id)) stat_info.push_back(std::move(entry));
			break;
		case Interest::listing_stats:
		{
			if (!append_listing_group(*this, std::get<trade::Catalog>(request).ids, reply.choices))
			{
				message = "Some listing stats are not in the trade catalog";
				return;
			}
			for (auto& entry : reply.choices)
				if (!definition(entry.id)) stat_info.push_back(std::move(entry));
			break;
		}
		case Interest::catalog:
		{
			if (std::get<trade::Catalog>(request).section == "options")
			{
				auto group = picker == Picker::status  ? "status" :
				             picker == Picker::rarity  ? "rarity" :
				             picker == Picker::indexed ? "indexed" :
				                                         "currency";
				std::erase_if(reply.choices, [&](auto& row) { return row.group != group; });
			}
			else if (picker == Picker::currency && exchange && item)
			{
				std::erase_if(reply.choices, [&](auto& row) { return row.id == item->instrument; });
			}
			catalog = std::move(reply);
			break;
		}
		case Interest::link:
			if (std::holds_alternative<std::string>(std::get<trade::Link>(request).direction))
			{
				if (reply.draft) imported = std::move(reply.draft);
				else transfer_message = "No filters in this link";
			}
			else
			{
				link = std::move(reply.url);
			}
			break;
		case Interest::share:
			preview = std::move(reply.preview);
			clipboard = std::move(reply.share_code);
			break;
		default: break;
		}
	}

	bool TradePort::advance(Trade& owner, Time now)
	{
		bool changed = false;
		for (unsigned n = 0; n < slots_.size(); ++n)
		{
			auto& io = slots_[n];
			auto i = Interest(n);
			auto& wanted = owner.interest(i);
			if (io.sent != wanted.revision)
			{
				if (io.sent) io.read.cancel();
				if (owner.not_before(i) > now)
				{
					io.sent = 0;
					continue;
				}
				io.sent = wanted.revision;
				if (wanted.request)
				{
					auto ok = io.read.start(trade::Request{io.sent, *wanted.request}, now + 45s);
					if (!ok)
					{
						trade::Reply error;
						error.revision = io.sent;
						error.status = ok.error().operation;
						owner.deliver(i, std::move(error), now);
						changed = true;
					}
				}
			}
			if (!io.read.pending()) continue;
			auto result = io.read.take(now);
			if (result && !*result) continue;
			auto* reply = result && **result ? std::get_if<trade::Reply>(&***result) : nullptr;
			if (reply && reply->revision == io.sent) owner.deliver(i, std::move(*reply), now);
			else
			{
				trade::Reply error;
				error.revision = io.sent;
				error.status = !result   ? result.error().operation :
				               !**result ? service::describe((**result).error()) :
				                           "invalid trade response";
				owner.deliver(i, std::move(error), now);
			}
			changed = true;
		}
		return changed;
	}
	void TradePort::watch(Trade const& owner, session::Poll& poll, std::optional<Time>& until, Time now) const
	{
		for (unsigned i = 0; i < slots_.size(); ++i)
		{
			auto& io = slots_[i];
			auto& demand = owner.interest(Interest(i));
			if (demand.request && demand.revision != io.sent)
			{
				auto due = std::max(now, owner.not_before(Interest(i)));
				if (!until || *until > due) until = due;
			}
			io.read.watch(poll, until);
		}
	}
} // namespace retinue::poe2::companion
