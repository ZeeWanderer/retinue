module;
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <curl/curl.h>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import :json_p;

namespace retinue::service::trade
{
	std::string clean(std::string_view raw)
	{
		std::string result;
		bool space{};
		while (!raw.empty())
		{
			auto value = raw.substr(0, 1);
			if (raw.front() == '[')
			{
				auto end = raw.find(']');
				if (end != raw.npos)
				{
					value = raw.substr(1, end - 1);
					if (auto bar = value.find('|'); bar != value.npos) value.remove_prefix(bar + 1);
					raw.remove_prefix(end + 1);
				}
				else raw.remove_prefix(1);
			}
			else raw.remove_prefix(1);
			for (unsigned char c : value)
			{
				if (std::isspace(c)) space = !result.empty();
				else
				{
					if (space) result += ' ';
					result += char(c);
					space = false;
				}
			}
		}
		return result;
	}
	std::string lower(std::string s)
	{
		for (char& c : s)
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		return s;
	}
	std::string compact_key(std::string_view text)
	{
		std::string key;
		key.reserve(text.size());
		for (unsigned char c : text)
		{
			if (c >= 'A' && c <= 'Z') key += char(c + 'a' - 'A');
			else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) key += char(c);
		}
		return key;
	}
	bool token(std::string_view s, std::size_t limit)
	{
		return !s.empty() && s.size() <= limit &&
		       std::ranges::all_of(s,
				   [](unsigned char c)
				   {
					   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
					          c == '_';
				   });
	}
	std::string escape(std::string_view value)
	{
		if (value.empty()) return {};
		std::unique_ptr<char, decltype(&curl_free)> encoded(
			curl_easy_escape(nullptr, value.data(), int(value.size())), curl_free);
		return encoded ? encoded.get() : std::string{};
	}

	Index const& Book::operator[](Section section) const
	{
		static const Index empty;
		auto& pin = pins[unsigned(section)];
		return pin ? *pin : empty;
	}

	namespace
	{
		bool options(Index& out, Json group)
		{
			auto id = str(group, "id");
			if (id != "status_filters" && id != "type_filters" && id != "trade_filters") return true;
			return each(field(group, "filters"),
				[&](Json filter)
				{
					auto name = str(filter, "id");
					if (!((name == "status" && id == "status_filters") || (name == "rarity" && id == "type_filters") ||
							((name == "price" || name == "indexed") && id == "trade_filters")))
						return true;
					if (name == "price") name = "currency";
					return each(field(field(filter, "option"), "options"),
						[&](Json o)
						{
							Choice choice;
							choice.id = str(o, "id", 128);
							choice.label = str(o, "text");
							choice.group = name;
							if (choice.label.empty() || (choice.id.empty() && !yyjson_is_null(field(o, "id"))))
								return false;
							out.by_id.emplace(name + ":" + choice.id, out.entries.size());
							out.entries.push_back(std::move(choice));
							return out.entries.size() <= 1024;
						});
				});
		}

		bool stat(Index& out, std::string const& group, Json row)
		{
			Choice choice;
			choice.id = str(row, "id", 160);
			choice.label = clean(str(row, "text", 4096));
			choice.group = group == "rune" ? "augment" : group;
			if (!choice.id.starts_with(group + ".") || choice.label.empty()) return false;
			if (choice.id.contains(',') || out.by_id.contains(choice.id)) return true;
			if (auto* options = field(row, "option"))
			{
				each(field(options, "options"),
					[&](Json opt)
					{
						auto label = clean(str(opt, "text", 512));
						auto* id = field(opt, "id");
						if (!label.empty() && (yyjson_is_int(id) || !string(id, 160).empty()))
							choice.options.push_back(
								{yyjson_is_int(id) ? "n:" + std::to_string(yyjson_get_sint(id)) : "s:" + string(id),
									std::move(label)});
						return choice.options.size() <= 4096;
					});
				if (choice.options.empty() || choice.options.size() > 4096) return true;
			}
			else choice.numeric = choice.label.contains('#');
			auto offset = out.entries.size();
			out.by_id.emplace(choice.id, offset);
			if (group != "pseudo") out.matches[choice.group + ":" + shape(choice.label)].push_back(offset);
			out.entries.push_back(std::move(choice));
			return out.entries.size() <= 30000;
		}
	} // namespace

	Pin index(Section section, std::string_view bytes)
	{
		auto doc = document(bytes);
		if (!doc) return {};
		auto data = std::make_shared<Index>();
		data->section = section;
		std::set<std::pair<std::string, std::string>> seen;
		auto ok = each(field(yyjson_doc_get_root(doc.get()), "result"),
			[&](Json group)
			{
				if (section == Section::filters) return options(*data, group);
				auto id = str(group, "id");
				if (section == Section::leagues)
				{
					auto label = str(group, "text");
					auto realm = str(group, "realm");
					if (id.empty() || label.empty() || (!realm.empty() && realm != "poe2")) return true;
					data->by_id.emplace(id, data->entries.size());
					data->entries.push_back({id, label, "league", {}, false, {}});
					return data->entries.size() <= 256;
				}
				return each(field(group, "entries"),
					[&](Json row)
					{
						if (section == Section::stats) return stat(*data, id, row);
						Choice c;
						if (section == Section::items)
						{
							c.id = str(row, "type");
							if (c.id.empty()) return true;
							if (yyjson_is_true(field(field(row, "flags"), "unique"))) c.label = str(row, "name");
							if (!seen.emplace(c.id, c.label).second) return true;
							c.group = id;
							data->matches[c.id].push_back(data->entries.size());
						}
						else
						{
							c.id = str(row, "id", 128);
							c.label = str(row, "text");
							c.icon = str(row, "image", 2048);
							c.group = str(group, "label");
							if (!token(c.id) || c.id == "sep" || c.label.empty() || data->by_id.contains(c.id))
								return true;
							data->matches[c.label].push_back(data->entries.size());
						}
						data->by_id.emplace(c.id, data->entries.size());
						data->entries.push_back(std::move(c));
						return data->entries.size() <= 30000;
					});
			});
		if (!ok || data->entries.empty()) return {};
		if (section == Section::filters)
			for (auto group : {"status", "currency", "indexed", "rarity"})
				if (std::ranges::none_of(data->entries, [&](auto& e) { return e.group == group; })) return {};
		// The first field is the visible name. A unique's underlying base isn't
		// another name for it, or a search for a base returns every variant.
		data->search_keys.reserve(data->entries.size());
		for (auto& row : data->entries)
		{
			auto key = compact_key(row.label.empty() ? row.id : row.label);
			if (section != Section::items && row.label != row.id) key += ' ' + compact_key(row.id);
			key += ' ' + compact_key(row.group);
			data->search_keys.push_back(std::move(key));
		}
		return data;
	}
} // namespace retinue::service::trade
