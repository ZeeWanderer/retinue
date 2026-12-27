module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <openssl/evp.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>
#include <zlib.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import :json_p;

namespace retinue::service::trade
{
	namespace
	{
		constexpr std::string_view prefix = "exile-market:1:";
		enum class Format
		{
			url,
			share
		};

		std::string encode(std::string_view text, Format format)
		{
			if (text.empty() || text.size() > (format == Format::share ? share_limit : 65536)) return {};
			z_stream z{};
			if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
			std::vector<unsigned char> buffer(deflateBound(&z, text.size()));
			z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
			z.avail_in = text.size();
			z.next_out = buffer.data();
			z.avail_out = buffer.size();
			auto result = deflate(&z, Z_FINISH);
			deflateEnd(&z);
			if (result != Z_STREAM_END) return {};
			std::string out(4 * ((z.total_out + 2) / 3) + 1, '\0');
			auto length = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), buffer.data(), z.total_out);
			if (length <= 0) return {};
			out.resize(length);
			if (format == Format::share) return out;
			while (out.ends_with('=')) out.pop_back();
			std::ranges::replace(out, '+', '-');
			std::ranges::replace(out, '/', '_');
			return out;
		}
		std::string decode(std::string value, Format format)
		{
			if (value.size() < 24 || value.size() > share_limit || value.size() % 4 == 1) return {};
			if (format == Format::url)
			{
				if (value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
					value.npos)
					return {};
				std::ranges::replace(value, '-', '+');
				std::ranges::replace(value, '_', '/');
				value.append((4 - value.size() % 4) % 4, '=');
			}
			else if (value.size() % 4) return {};
			unsigned pad = value.ends_with("==") ? 2 : value.ends_with('=') ? 1 : 0;
			std::vector<unsigned char> buffer(value.size());
			auto count =
				EVP_DecodeBlock(buffer.data(), reinterpret_cast<unsigned char const*>(value.data()), value.size());
			if (count <= int(pad)) return {};
			if (format == Format::share)
			{
				std::string canonical(value.size() + 1, '\0');
				int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(canonical.data()), buffer.data(), count - pad);
				if (n != int(value.size()) || std::string_view(canonical.data(), n) != value) return {};
			}
			std::string json((format == Format::share ? share_limit : 65536) + 1, '\0');
			z_stream z{};
			if (inflateInit2(&z, 31) != Z_OK) return {};
			z.next_in = buffer.data();
			z.avail_in = count - pad;
			z.next_out = reinterpret_cast<Bytef*>(json.data());
			z.avail_out = json.size();
			auto result = inflate(&z, Z_FINISH);
			inflateEnd(&z);
			if (result != Z_STREAM_END || z.avail_in || z.total_out >= json.size()) return {};
			json.resize(z.total_out);
			return json;
		}

		bool only(Json row, std::initializer_list<std::string_view> keys)
		{
			if (!row) return true;
			std::set<std::string> seen;
			return pairs(row,
				[&](Json key, Json)
				{
					auto name = string(key);
					return std::ranges::find(keys, name) != keys.end() && seen.emplace(name).second;
				});
		}
		bool range(Json value, Bounds& out, bool option = false)
		{
			if (!only(value, {"min", "max", "option"}) || (!option && field(value, "option"))) return false;
			auto read = [&](char const* key, std::optional<double>& n)
			{
				auto v = field(value, key);
				if (!v || yyjson_is_null(v)) return true;
				if (!yyjson_is_num(v) || std::abs(yyjson_get_num(v)) > 1e9) return false;
				n = yyjson_get_num(v);
				return true;
			};
			return read("min", out.min) && read("max", out.max) && (!out.min || !out.max || *out.min <= *out.max);
		}
		bool option(Json obj, char const* name, std::string& result)
		{
			auto v = field(obj, name);
			if (!v) return true;
			if (!only(v, {"option"})) return false;
			result = str(v, "option");
			return !result.empty();
		}
		bool section(Json obj, char const* name, Json& values, std::initializer_list<std::string_view> allowed)
		{
			auto s = field(obj, name);
			values = field(s, "filters");
			return only(s, {"filters", "disabled"}) &&
			       (!field(s, "disabled") || yyjson_is_false(field(s, "disabled"))) && only(values, allowed);
		}
		bool read_groups(Json list, Draft& d)
		{
			unsigned count{};
			return yyjson_arr_size(list) <= 32 &&
			       each(list,
					   [&](Json group)
					   {
						   if (!only(group, {"type", "value", "disabled", "filters"}) ||
							   (field(group, "disabled") && !yyjson_is_false(field(group, "disabled"))))
							   return false;
						   Group g;
						   g.mode = str(group, "type");
						   if (!range(field(group, "value"), g.count)) return false;
						   if (!each(field(group, "filters"),
								   [&](Json row)
								   {
									   if (++count > 160 || !only(row, {"id", "value", "disabled"})) return false;
									   auto& filter = g.filters.emplace_back();
									   filter.id = str(row, "id", 160);
									   if (filter.id.empty() ||
										   (field(row, "disabled") && !yyjson_is_bool(field(row, "disabled"))))
										   return false;
									   filter.disabled = yyjson_is_true(field(row, "disabled"));
									   auto value = field(row, "value");
									   if (auto id = field(value, "option"))
									   {
										   if (!only(value, {"option"})) return false;
										   if (yyjson_is_int(id))
											   filter.option = "n:" + std::to_string(yyjson_get_sint(id));
										   else if (!string(id, 160).empty()) filter.option = "s:" + string(id);
										   else return false;
										   return true;
									   }
									   return range(value, filter.bounds);
								   }))
							   return false;
						   if (g.filters.empty()) return g.mode == "and" && !g.count.min && !g.count.max;
						   d.groups.push_back(std::move(g));
						   return true;
					   });
		}
		bool read_market(Json root, Draft& d)
		{
			if (!only(root, {"status", "type", "name", "stats", "filters"})) return false;
			d.base = str(root, "type");
			d.name = str(root, "name");
			if (d.base.empty() || (field(root, "name") && d.name.empty())) return false;
			auto sections = field(root, "filters");
			Json listing, types, misc;
			if (!only(sections, {"type_filters", "misc_filters", "trade_filters"}) ||
				!section(sections, "trade_filters", listing, {"price", "collapse", "indexed"}) ||
				!section(sections, "type_filters", types, {"rarity", "ilvl"}) ||
				!section(sections, "misc_filters", misc, {"ilvl"}))
				return false;
			// Older shared searches put item level in misc_filters. Never merge conflicting bounds.
			auto level = field(types, "ilvl");
			if (auto previous = field(misc, "ilvl"))
			{
				if (level) return false;
				level = previous;
			}
			auto price = field(listing, "price");
			std::string collapse;
			if (!option(listing, "collapse", collapse) ||
				(!collapse.empty() && collapse != "true" && collapse != "false"))
				return false;
			d.ungrouped = collapse != "true";
			d.currency = str(price, "option");
			if (field(price, "option") && d.currency.empty()) return false;
			return range(price, d.price, true) && range(level, d.level) && option(types, "rarity", d.rarity) &&
			       option(listing, "indexed", d.indexed) &&
			       (!field(root, "stats") || read_groups(field(root, "stats"), d));
		}
		bool read_exchange(Json root, Draft& d)
		{
			auto ids = [](Json array, std::vector<std::string>& dst)
			{
				return yyjson_arr_size(array) <= 32 &&
				       each(array,
						   [&](Json id)
						   {
							   dst.push_back(string(id, 128));
							   return token(dst.back());
						   }) &&
				       !dst.empty();
			};
			auto collapse = field(root, "collapse");
			if (!only(root, {"have", "want", "stock", "collapse", "status"}) || (collapse && !yyjson_is_bool(collapse)))
				return false;
			d.ungrouped = !yyjson_is_true(collapse);
			return ids(field(root, "have"), d.have) && ids(field(root, "want"), d.want) &&
			       range(field(root, "stock"), d.stock);
		}
	} // namespace

	namespace
	{
		bool parse_favorite(Json request, bool exchange, Draft& d)
		{
			auto* query = field(request, "query");
			if (!option(query, "status", d.status) || d.status.empty()) return false;
			if (exchange)
			{
				if (!only(request, {"engine", "query", "sort"}) || str(request, "engine") != "new" ||
					!read_exchange(query, d))
					return false;
			}
			else if (!only(request, {"query", "sort"}) || !read_market(query, d)) return false;
			auto* sort = field(request, "sort");
			if (!sort) return true;
			if (yyjson_obj_size(sort) > 1) return false;
			return pairs(sort,
				[&](Json key, Json value)
				{
					d.sort = string(key, 32);
					auto direction = string(value, 4);
					d.descending = direction == "desc";
					return !d.sort.empty() && (d.descending || direction == "asc");
				});
		}

		bool flatten(
			Collection& rows, Json entry, std::optional<unsigned> parent, bool folder, bool exchange, unsigned depth)
		{
			if (rows.size() >= 256 || (folder && depth > 64)) return false;
			auto id = unsigned(rows.size());
			auto& row = rows.emplace_back();
			row.parent = parent;
			row.name = str(entry, "name");
			row.color = str(entry, "color", 32);
			if (row.name.empty() || (field(entry, "color") && row.color.empty())) return false;
			if (!folder)
				return only(entry, {"name", "color", "request"}) &&
				       parse_favorite(field(entry, "request"), exchange, row.draft.emplace());
			if (!only(entry, {"name", "color", "favorites", "children"})) return false;
			return each(field(entry, "favorites"),
					   [&](Json f) { return flatten(rows, f, id, false, exchange, depth + 1); }) &&
			       each(field(entry, "children"),
					   [&](Json f) { return flatten(rows, f, id, true, exchange, depth + 1); });
		}
	} // namespace

	Collection decode_share(std::string_view code)
	{
		if (!code.starts_with(prefix) || code.size() > share_limit) return {};
		auto bytes = decode(std::string(code.substr(prefix.size())), Format::share);
		auto doc = document(bytes);
		if (!doc) return {};
		auto root = yyjson_doc_get_root(doc.get());
		auto kind = str(root, "kind"), type = str(root, "type");
		if (!only(root, {"game", "type", "kind", "entry"}) || str(root, "game") != "poe2" ||
			(kind != "search" && kind != "exchange") || (type != "folder" && type != "favorite"))
			return {};
		Collection rows;
		if (!flatten(rows, field(root, "entry"), {}, type == "folder", kind == "exchange", 1)) return {};
		return rows;
	}

	std::string encode_share(std::string_view json)
	{
		auto payload = encode(json, Format::share);
		if (payload.empty() || prefix.size() + payload.size() > share_limit) return {};
		return std::string(prefix) + payload;
	}

	std::string encode_link(std::string_view league, bool exchange, std::string_view query)
	{
		auto payload = encode(query, Format::url);
		if (payload.empty()) return {};
		auto url = std::string("https://pathofexile2.com/trade/") + (exchange ? "exchange" : "search") + "/poe2/" +
		           escape(league) + "/" + payload;
		return url.size() <= url_limit ? url : std::string{};
	}

	std::optional<Draft> decode_link(std::string_view url)
	{
		if (!url.starts_with("https://") || url.size() > url_limit || url.find_first_of("?#") != url.npos) return {};
		url.remove_prefix(8);
		if (url.starts_with("www.")) url.remove_prefix(4);
		auto take = [&]
		{
			auto split = url.find('/');
			auto part = url.substr(0, split);
			url.remove_prefix(split == url.npos ? url.size() : split + 1);
			return part;
		};
		auto host = take();
		auto style = take();
		if (host == "pathofexile2.com")
		{
			if ((style.size() == 2 || (style.size() == 5 && style[2] == '-')) && token(style)) style = take();
			if (style != "trade") return {};
		}
		else if (host != "pathofexile.com" || style != "trade2") return {};
		auto kind = take();
		if ((kind != "search" && kind != "exchange") || take() != "poe2" || take().empty()) return {};
		auto unpacked = decode(std::string(url), Format::url);
		auto doc = document(unpacked);
		if (!doc) return {};
		auto root = yyjson_doc_get_root(doc.get());
		Draft d;
		if (!option(root, "status", d.status) || d.status.empty()) return {};
		if (!(kind == "exchange" ? read_exchange(root, d) : read_market(root, d))) return {};
		return d;
	}
} // namespace retinue::service::trade
