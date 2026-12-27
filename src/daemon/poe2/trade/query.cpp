module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import retinue.document;
import :json_p;

namespace retinue::service::trade
{
	std::optional<Section> section_for(std::string_view label)
	{
		if (label == "leagues") return Section::leagues;
		if (label == "options") return Section::filters;
		if (label == "items" || label == "item_bases") return Section::items;
		if (label == "stats") return Section::stats;
		if (label == "currencies") return Section::currencies;
		return {};
	}

	namespace
	{
		using json::Object;
		void numeric(Object target, char const* name, double n)
		{
			if (std::trunc(n) == n) yyjson_mut_obj_add_sint(target.doc(), target.node, name, std::int64_t(n));
			else yyjson_mut_obj_add_real(target.doc(), target.node, name, n);
		}
		bool present(Bounds b)
		{
			return b.min || b.max;
		}
		bool integral(Bounds b, double min, double max)
		{
			auto valid = [=](std::optional<double> v)
			{
				return !v || (*v >= min && *v <= max && *v == std::trunc(*v));
			};
			return valid(b.min) && valid(b.max) && (!b.min || !b.max || *b.min <= *b.max);
		}
		void bounds(Object target, Bounds b)
		{
			if (b.min) numeric(target, "min", *b.min);
			if (b.max) numeric(target, "max", *b.max);
		}
		void option(Object target, char const* name, std::string_view value)
		{
			if (!value.empty()) target.object(name).text("option", value);
		}

		bool league(Reply& reply, Book const& book, std::string const& chosen, std::string const& observed)
		{
			auto& leagues = book[Section::leagues];
			if (!chosen.empty()) reply.league = chosen;
			else if (leagues.by_id.contains(observed)) reply.league = observed;
			else if (!leagues.entries.empty()) reply.league = leagues.entries.front().id;
			if (!leagues.by_id.contains(reply.league))
				reply.status = leagues.entries.empty() ? "catalog_unavailable" : "invalid_league";
			return reply.status.empty();
		}
		// Prefer the longest whole base ("Gold Ring" over "Ring") at each
		// position. Two unrelated matches do not identify a type reliably.
		std::string_view base_in(std::string_view name, Index const& items)
		{
			std::string_view found;
			while (!name.empty())
			{
				auto word = name.substr(0, name.find(' '));
				for (auto prefix = name; !prefix.empty();)
				{
					if (items.by_id.contains(prefix) && !prefix.contains('"'))
					{
						if (!found.empty() && found != prefix) return {};
						word = found = prefix;
						break;
					}
					auto space = prefix.rfind(' ');
					if (space == prefix.npos) break;
					prefix = prefix.substr(0, space);
				}
				if (word.size() == name.size()) break;
				name.remove_prefix(word.size() + 1);
			}
			return found;
		}
		void page(Reply& reply, Catalog const& op, Book const& book)
		{
			auto section = section_for(op.section);
			if (!section)
			{
				reply.status = "invalid_section";
				return;
			}
			auto& data = book[*section];
			if (!op.ids.empty())
			{
				for (auto& id : op.ids)
				{
					if (op.section == "item_bases")
					{
						auto base = base_in(id, data);
						if (!base.empty()) reply.choices.push_back({id, std::string(base), "base", {}, false, {}});
						continue;
					}
					auto found = data.by_id.find(id);
					if (found != data.by_id.end()) reply.choices.push_back(data.entries[found->second]);
				}
				reply.total = reply.choices.size();
				return;
			}
			auto limit = op.limit ? op.limit : 100u;
			auto append = [&](Choice const& row)
			{
				if (reply.total++ < op.offset) return;
				if (reply.choices.size() < limit) reply.choices.push_back(row);
				else reply.next = op.offset + limit;
			};
			if (op.contains.empty())
			{
				for (auto& row : data.entries) append(row);
				return;
			}
			auto needle = compact_key(op.contains);
			std::vector<std::string> terms;
			std::string_view rest = op.contains;
			while (!rest.empty())
			{
				auto end = rest.find_first_of(" \t\r\n");
				auto term = compact_key(rest.substr(0, end));
				if (!term.empty()) terms.push_back(std::move(term));
				if (end == rest.npos) break;
				rest.remove_prefix(end + 1);
			}
			// Rank the entire catalog before applying the offset. Ties, stats and
			// currencies all retain the provider's order.
			std::array<std::vector<unsigned>, 4> matches;
			for (unsigned i = 0; i < data.entries.size(); ++i)
			{
				auto& row = data.entries[i];
				if (needle.empty())
				{
					if (row.label.contains(op.contains) || row.id.contains(op.contains)) append(row);
					continue;
				}
				std::string_view key = data.search_keys[i];
				auto name = key.substr(0, key.find(' '));
				if (*section == Section::items && name.contains(needle))
				{
					unsigned rank = name == needle ? 0 : name.starts_with(needle) ? 1 : 2;
					matches[rank].push_back(i);
				}
				else if (std::ranges::all_of(terms, [&](auto& term) { return key.contains(term); }))
				{
					matches[3].push_back(i);
				}
			}
			for (auto& bucket : matches)
				for (auto i : bucket) append(data.entries[i]);
		}

		bool stat(Object group, yyjson_mut_val* array, Filter const& filter, std::string const& id, Index const& stats)
		{
			auto found = stats.by_id.find(id);
			if (found == stats.by_id.end()) return false;
			auto& definition = stats.entries[found->second];
			auto row = group.add(array);
			row.text("id", id);
			row.flag("disabled", filter.disabled);
			auto value = row.object("value");
			if (definition.options.empty())
			{
				if (!filter.option.empty() || (present(filter.bounds) && !definition.numeric)) return false;
				bounds(value, filter.bounds);
			}
			else
			{
				auto& key = filter.option;
				if (present(filter.bounds) ||
					std::ranges::none_of(definition.options, [&](auto& opt) { return key == opt.id; }))
					return false;
				if (key.starts_with("n:"))
				{
					std::int64_t n{};
					auto [end, err] = std::from_chars(key.data() + 2, key.data() + key.size(), n);
					if (err != std::errc{} || end != key.data() + key.size()) return false;
					yyjson_mut_obj_add_sint(value.doc(), value.node, "option", n);
				}
				else value.text("option", std::string_view(key).substr(2));
			}
			return true;
		}

		bool groups(Object query, Object sections, Object types, Object misc, Draft const& d, Item const* item,
			Index const& index)
		{
			auto* array = query.array("stats");
			std::optional<Object> equipment;
			std::optional<Object> requirements;
			std::set<std::string> properties;
			auto add = [&](std::string_view mode, Bounds count)
			{
				auto entry = query.add(array);
				entry.text("type", mode);
				if (present(count)) bounds(entry.object("value"), count);
				return entry;
			};
			if (d.groups.empty()) add("and", {}).array("filters");
			for (auto& g : d.groups)
			{
				if (g.filters.empty()) return false;
				auto enabled = std::ranges::count_if(g.filters, [](auto& f) { return !f.disabled; });
				if (g.mode == "count")
				{
					if (!present(g.count) || !integral(g.count, 0, enabled ? enabled : g.filters.size())) return false;
				}
				else if (g.mode == "mercenary")
				{
					if (g.count.max || !integral(g.count, 1, 1e9)) return false;
				}
				else if (present(g.count) || (g.mode != "and" && g.mode != "not" && g.mode != "if")) return false;
				auto group = add(g.mode, g.count);
				auto* rows = group.array("filters");
				std::set<std::string> used;
				for (auto& f : g.filters)
				{
					if (!used.emplace(f.id).second) return false;
					if (g.mode == "mercenary" && !f.id.starts_with("mercenary.")) return false;
					// Evaluate retains disabled controls for re-enabling. Properties
					// and alternatives have no disabled field in the provider query.
					if (item && f.disabled && g.mode == "and") continue;
					if (item && std::ranges::none_of(item->modifiers,
									[&](auto& row)
									{
										return row.resolution == "resolved" && !f.id.empty() &&
										       (row.id == f.id || row.explicit_id == f.id);
									}))
						return false;
					if (f.id.starts_with("property."))
					{
						if (!item || g.mode != "and" || f.disabled || !f.option.empty() ||
							!properties.insert(f.id).second)
							return false;
						auto* name = f.id.c_str() + 9;
						if (f.id == "property.quality") bounds(types.object(name), f.bounds);
						else if (f.id == "property.lvl" || f.id == "property.str" || f.id == "property.dex" ||
								 f.id == "property.int")
						{
							if (!integral(f.bounds, 1, 10000)) return false;
							if (!requirements) requirements.emplace(sections.object("req_filters").object("filters"));
							bounds(requirements->object(name), f.bounds);
						}
						else if (f.id.starts_with("property.gem_")) bounds(misc.object(name), f.bounds);
						else
						{
							if (!equipment) equipment.emplace(sections.object("equipment_filters").object("filters"));
							bounds(equipment->object(name), f.bounds);
						}
					}
					else if (f.id.contains(','))
					{
						if (!item || g.mode != "and" || f.disabled) return false;
						auto count = add("count", {1, {}});
						auto* alternatives = count.array("filters");
						std::string_view rest = f.id;
						while (!rest.empty())
						{
							auto pos = rest.find(',');
							if (!stat(count, alternatives, f, std::string(rest.substr(0, pos)), index)) return false;
							if (pos == rest.npos) break;
							rest.remove_prefix(pos + 1);
						}
					}
					else if (!stat(group, rows, f, f.id, index)) return false;
				}
			}
			return true;
		}

		bool exchange_query(
			Query& out, Object root, Object query, Draft const& d, Index const& instruments, bool sharing = false)
		{
			if (d.have.empty() || d.want.empty() || !integral(d.stock, 1, 1e9) || !d.groups.empty() ||
				(!d.status.empty() && d.status != "online" && d.status != "any") ||
				(d.sort != "price" && d.sort != "stock" && !d.sort.empty()))
				return false;
			std::set<std::string> seen;
			auto insert = [&](char const* key, auto& ids)
			{
				auto* list = query.array(key);
				for (auto& id : ids)
				{
					if (!instruments.by_id.contains(id) || !seen.insert(id).second) return false;
					yyjson_mut_arr_add_strcpy(query.doc(), list, id.c_str());
				}
				return true;
			};
			if (!insert("have", d.have) || !insert("want", d.want)) return false;
			root.text("engine", "new");
			option(query, "status", d.status.empty() ? "online" : d.status);
			if (!d.ungrouped) query.flag("collapse", true);
			if (present(d.stock)) bounds(query.object("stock"), d.stock);
			// Exchange has no server sort. Only saved shares carry the display preference.
			if (sharing && !d.sort.empty()) root.object("sort").text(d.sort.c_str(), d.descending ? "desc" : "asc");
			out.have = d.have;
			out.want = d.want;
			out.exchange = true;
			return true;
		}

		bool item_query(Object root, Object query, Draft const& d, Item const* item, Book const& book)
		{
			constexpr std::array<std::string_view, 8> sorts{
				"price", "ilvl", "quality", "indexed", "lvl", "gem_level", "gem_sockets", "dps"};
			if (!d.sort.empty() && std::ranges::find(sorts, d.sort) == sorts.end()) return false;
			if (!integral(d.level, 1, 100) || d.price.min.value_or(0) < 0 || d.price.max.value_or(1) <= 0) return false;
			auto& items = book[Section::items];
			auto& options = book[Section::filters];
			auto status = d.status.empty() ? "securable" : d.status;
			auto base = item ? item->base : d.base;
			auto name = d.name;
			auto rarity = d.rarity;
			bool include_base = !d.omit_base;
			if (item)
			{
				if (!item->unavailable.empty() || (present(d.level) && !item->level)) return false;
				if (item->rarity == "Unique")
				{
					if (name.empty()) name = item->name;
					if (name.empty() || (!item->name.empty() && name != item->name) ||
						(item->name.empty() && std::ranges::find(item->variants, name) == item->variants.end()))
						return false;
				}
				else if (!name.empty()) return false;
				if (item->base_required) include_base = true;
				if (rarity.empty() && item->rarity != "Gem" && item->rarity != "Quest") rarity = lower(item->rarity);
				if (rarity == "any") rarity.clear();
			}
			else
			{
				auto it = items.matches.find(base);
				if (!include_base || it == items.matches.end() || !d.conditions.empty()) return false;
				if (!name.empty() &&
					std::ranges::none_of(it->second, [&](auto i) { return items.entries[i].label == name; }))
					return false;
			}
			if (!name.empty()) rarity = "unique";
			if (!options.by_id.contains("status:" + status) ||
				(!d.currency.empty() && !options.by_id.contains("currency:" + d.currency)) ||
				(!d.indexed.empty() && !options.by_id.contains("indexed:" + d.indexed)) ||
				(!rarity.empty() && rarity != "unique" && !options.by_id.contains("rarity:" + rarity)))
				return false;
			if (include_base) query.text("type", base);
			if (!name.empty()) query.text("name", name);
			option(query, "status", status);
			auto sections = query.object("filters");
			auto types = sections.object("type_filters").object("filters");
			option(types, "rarity", rarity);
			if (present(d.level)) bounds(types.object("ilvl"), d.level);
			if (item) option(types, "category", item->category);
			auto trade = sections.object("trade_filters").object("filters");
			auto price = trade.object("price");
			auto limits = d.price;
			if (!limits.min) limits.min = 0;
			bounds(price, limits);
			if (!d.currency.empty()) price.text("option", d.currency);
			if (!d.ungrouped) option(trade, "collapse", "true");
			option(trade, "indexed", d.indexed);
			auto misc = sections.object("misc_filters").object("filters");
			std::set<std::string> seen;
			for (auto& flag : d.conditions)
			{
				if (!item || !seen.insert(flag).second) return false;
				if (flag == "Cultivated Vaal Unique" || flag == "Not Cultivated Vaal Unique")
				{
					if (item->rarity != "Unique" || !seen.insert("mutated").second) return false;
					option(misc, "mutated", flag == "Cultivated Vaal Unique" ? "true" : "false");
					continue;
				}
				if (flag == "Identified" || flag == "Unidentified")
				{
					if (!std::ranges::contains(item->conditions, "Unidentified") || !seen.insert("identified").second)
						return false;
					option(misc, "identified", flag == "Identified" ? "true" : "false");
					continue;
				}
				if (flag == "Modifiable")
				{
					if (!std::ranges::contains(item->conditions, flag)) return false;
					for (auto key : {"corrupted", "twice_corrupted", "mirrored", "sanctified"})
						option(misc, key, "false");
					continue;
				}
				static const std::map<std::string, char const*> keys{{"Corrupted", "corrupted"},
					{"Twice Corrupted", "twice_corrupted"}, {"Mirrored", "mirrored"}, {"Split", "split"},
					{"Sanctified", "sanctified"}};
				auto key = keys.find(flag);
				if (key == keys.end()) return false;
				if (flag != "Split" && std::ranges::contains(d.conditions, "Modifiable")) return false;
				bool value = std::ranges::find(item->conditions, flag) != item->conditions.end();
				option(misc, key->second, value ? "true" : "false");
			}
			if (!groups(query, sections, types, misc, d, item, book[Section::stats])) return false;
			root.object("sort").text(d.sort.empty() ? "price" : d.sort.c_str(), d.descending ? "desc" : "asc");
			return true;
		}
	} // namespace

	bool shared_query(json::Object root, Draft const& draft, Book const& book)
	{
		auto query = root.object("query");
		if (draft.want.empty()) return item_query(root, query, draft, nullptr, book);
		Query exchange;
		return exchange_query(exchange, root, query, draft, book[Section::currencies], true);
	}

	Draft const* Intent::comparison() const
	{
		if (auto* search = std::get_if<Search>(&input.operation)) return &search->draft;
		if (auto* restore = std::get_if<Restore>(&input.operation)) return &restore->draft;
		return nullptr;
	}

	Query prepare(Intent const& intent, Book const& book)
	{
		Query out;
		auto& reply = out.reply;
		reply.revision = intent.input.revision;
		reply.status = intent.error;
		if (!reply.status.empty()) return out;
		auto& op = intent.input.operation;
		if (auto* q = std::get_if<Inspect>(&op))
		{
			reply.item = inspect(q->text, book, q->evaluate ? ItemPurpose::evaluate : ItemPurpose::inspect, q->recipes);
			if (!reply.item) reply.status = "invalid_item";
			else if (q->evaluate)
			{
				league(reply, book, q->league, intent.observed);
				reply.choices = book[Section::leagues].entries;
				auto& options = book[Section::filters].entries;
				reply.choices.insert(reply.choices.end(), options.begin(), options.end());
				if (book.incomplete) reply.status = "catalog_unavailable";
				reply.item->prediction_available = reply.status.empty() && prediction_frame(*reply.item).has_value();
			}
			return out;
		}
		if (book.incomplete)
		{
			reply.status = "catalog_unavailable";
			return out;
		}
		if (auto* rows = intent.collection())
		{
			convert(reply, *rows, std::holds_alternative<Import>(op), book);
			return out;
		}
		if (auto* q = std::get_if<Catalog>(&op))
		{
			if (!q->ids.empty() || league(reply, book, q->league, intent.observed)) page(reply, *q, book);
			return out;
		}
		if (auto* q = std::get_if<Prices>(&op))
		{
			league(reply, book, q->league, intent.observed);
			if (q->rates) out.currencies = book.pins[unsigned(Section::currencies)];
			return out;
		}
		if (auto* q = std::get_if<Estimate>(&op))
		{
			if (!league(reply, book, q->league, intent.observed)) return out;
			auto item = inspect(q->text, book, ItemPurpose::estimate);
			if (item)
			{
				out.body = prediction(*item, book[Section::stats], reply.league, q->details);
				if (q->details && !out.body.empty()) out.factors = std::move(item->modifiers);
			}
			if (out.body.empty()) reply.status = "ineligible";
			return out;
		}
		Draft d;
		bool link = false;
		if (auto* comparison = intent.comparison())
		{
			d = *comparison;
			if (auto* q = std::get_if<Search>(&op))
			{
				out.refresh = q->refresh;
				out.automatic = q->automatic;
			}
		}
		else if (intent.imported)
		{
			d = *intent.imported;
			link = true;
		}
		else
		{
			reply.status = "invalid_request";
			return out;
		}
		if (!league(reply, book, d.league, intent.observed)) return out;
		std::optional<Item> item;
		if (!d.copied_item.empty())
		{
			item = inspect(d.copied_item, book, ItemPurpose::evaluate);
			if (!item)
			{
				reply.status = "invalid_item";
				return out;
			}
			if (!item->instrument.empty())
			{
				d.want = {item->instrument};
				d.have = {d.currency};
			}
		}
		json::Document doc;
		Object root{doc, doc.root};
		auto query = root.object("query");
		bool valid = d.want.empty() ? item_query(root, query, d, item ? &*item : nullptr, book) :
		                              exchange_query(out, root, query, d, book[Section::currencies]);
		if (!valid)
		{
			reply.status = "invalid_filters";
			return out;
		}
		if (link)
		{
			doc.root = query.node;
			auto encoded = doc.encode();
			if (encoded) reply.url = encode_link(reply.league, out.exchange, *encoded);
			if (reply.url.empty()) reply.status = "invalid_link";
			d.league = reply.league;
			reply.draft = std::move(d);
		}
		else
		{
			auto body = doc.encode();
			if (body) out.body = std::move(*body);
			else reply.status = "invalid_query";
		}
		return out;
	}
} // namespace retinue::service::trade
