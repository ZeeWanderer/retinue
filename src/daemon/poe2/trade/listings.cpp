module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.datasets;
import retinue.operations;
import :json_p;

namespace retinue::service::trade
{
	namespace
	{
		Listing seller(Json row)
		{
			Listing value;
			auto* data = field(row, "listing");
			auto* account = field(data, "account");
			value.id = str(row, "id", 128);
			value.account = str(account, "name");
			value.online = yyjson_is_obj(field(account, "online"));
			value.indexed_ms = query::timestamp(str(data, "indexed", 64)).value_or(0);
			value.method = str(data, "type", 32);
			value.whisper = str(data, "whisper", 4096);
			return value;
		}
		Property property(Json prop)
		{
			auto name = clean(str(prop, "name", 512));
			Property line;
			std::vector<std::pair<std::string, unsigned>> values;
			each(field(prop, "values"),
				[&](Json pair)
				{
					auto value = clean(string(yyjson_arr_get_first(pair), 512));
					if (value.empty()) return false;
					values.emplace_back(std::move(value), yyjson_get_uint(yyjson_arr_get(pair, 1)));
					return values.size() < 32;
				});
			auto append = [&](unsigned index)
			{
				auto start = line.text.size();
				line.text += values[index].first;
				line.values.emplace_back(start, line.text.size(), values[index].second);
			};
			if (name.contains("{0}"))
			{
				for (std::size_t i = 0; i < name.size();)
				{
					unsigned index{};
					if (name[i] == '{')
					{
						auto [end, error] = std::from_chars(name.data() + i + 1, name.data() + name.size(), index);
						if (error == std::errc{} && end != name.data() + name.size() && *end == '}' &&
							index < values.size())
						{
							append(index);
							i = end - name.data() + 1;
							continue;
						}
					}
					line.text += name[i++];
				}
			}
			else
			{
				bool reversed = number(prop, "displayMode") == 1 && !values.empty();
				if (!reversed && !name.empty()) line.text = name + (values.empty() ? "" : ": ");
				for (unsigned i = 0; i < values.size(); ++i)
				{
					if (i) line.text += ", ";
					append(i);
				}
				if (reversed && !name.empty()) line.text += " " + name;
			}
			return line;
		}

		std::optional<unsigned> level(Json prop)
		{
			auto value = string(yyjson_arr_get_first(yyjson_arr_get_first(field(prop, "values"))), 128);
			unsigned n{};
			auto end = value.data() + value.size();
			auto [pos, ec] = std::from_chars(value.data(), end, n);
			if (ec != std::errc{} || n > 100 || (pos != end && *pos != ' ')) return {};
			return n;
		}

		void preview(Listing& row, Json src)
		{
			auto& item = row.item;
			constexpr std::array kinds = {
				"Normal", "Magic", "Rare", "Unique", "Gem", "Currency", "Divination", "Quest"};
			auto frame = number(src, "frameType");
			if (frame < kinds.size()) item.rarity = kinds[frame];
			item.name = clean(str(src, "name"));
			item.base = clean(str(src, "typeLine"));
			if (item.base.empty()) item.base = clean(str(src, "baseType"));
			item.level = number(src, "ilvl");
			row.icon = str(src, "icon", 2048);
			if (yyjson_is_false(field(src, "identified"))) item.conditions.push_back("Unidentified");
			if (yyjson_is_true(field(src, "doubleCorrupted"))) item.conditions.push_back("Twice Corrupted");
			else if (yyjson_is_true(field(src, "corrupted"))) item.conditions.push_back("Corrupted");
			if (yyjson_is_true(field(src, "duplicated")) || yyjson_is_true(field(src, "mirrored")))
				item.conditions.push_back("Mirrored");
			if (yyjson_is_true(field(src, "split"))) item.conditions.push_back("Split");
			if (yyjson_is_true(field(src, "sanctified"))) item.conditions.push_back("Sanctified");
			if (item.rarity == "Unique" && yyjson_is_true(field(src, "mutated")))
				item.conditions.push_back("Cultivated Vaal Unique");
			if (auto sockets = field(src, "sockets"); yyjson_is_arr(sockets) && yyjson_arr_size(sockets) <= 100)
				row.sockets = yyjson_arr_size(sockets);
			each(field(src, "requirements"),
				[&](Json prop)
				{
					if (clean(str(prop, "name")) == "Level") row.required_level = level(prop);
					auto part = property(prop);
					if (!part.text.empty() && part.text.size() <= 512) item.requirements.push_back(std::move(part));
					return item.requirements.size() < 16;
				});
			for (auto key : {"properties", "additionalProperties", "socketableProperties"})
				each(field(src, key),
					[&](Json prop)
					{
						if (number(prop, "type") == 109) return true;
						if (std::string_view(key) == "properties" && frame == 4 && number(prop, "type") == 5)
							row.gem_level = level(prop);
						auto line = property(prop);
						if (!line.text.empty() && line.text.size() <= 1024 && item.properties.size() < 64)
							item.properties.push_back(std::move(line));
						return item.properties.size() < 64;
					});
			if (frame == 4 && row.sockets && *row.sockets && item.properties.size() < 64 &&
				std::ranges::none_of(item.properties, [](auto& p) { return p.text.starts_with("Sockets:"); }))
			{
				auto& line = item.properties.emplace_back("Sockets: " + std::to_string(*row.sockets));
				line.values.emplace_back(9, line.text.size(), 0);
			}
			for (auto section : {"enchant", "rune", "bonded", "skill", "implicit", "utility", "explicit", "fractured",
					 "desecrated", "mutated", "crafted", "veiled"})
			{
				auto key = std::string(section) + "Mods";
				each(field(src, key.c_str()),
					[&](Json value)
					{
						if (item.modifiers.size() >= 96) return false;
						auto line = clean(yyjson_is_obj(value) ? str(value, "description", 2048) : string(value, 2048));
						if (!line.empty())
						{
							auto& mod = item.modifiers.emplace_back();
							mod.section = key == "runeMods" ? "augment" : section;
							mod.text = std::move(line);
						}
						return true;
					});
			}
			auto hashes = field(field(src, "extended"), "hashes");
			if (yyjson_obj_size(hashes) > 32 || !pairs(hashes,
													[&](Json key, Json values)
													{
														auto prefix = string(key) + ".";
														if (yyjson_arr_size(values) > 32) return false;
														return each(values,
															[&](Json pair)
															{
																auto id = string(yyjson_arr_get_first(pair), 160);
																if (!id.starts_with(prefix) ||
																	id.size() == prefix.size())
																	return false;
																if (!std::ranges::contains(row.stat_ids, id))
																	row.stat_ids.push_back(std::move(id));
																return row.stat_ids.size() <= 32;
															});
													}))
				row.stat_ids.clear();
			properties(item, ItemPurpose::listing);
			for (auto& mod : item.modifiers)
			{
				if (mod.id == "property.dps") row.dps = mod.value;
				if (mod.id == "property.quality" && mod.value && *mod.value >= 0 && *mod.value <= 1000)
					row.quality = static_cast<unsigned>(*mod.value);
			}
		}

		bool exchange(Reply& out, Json data, Query const& query)
		{
			if (yyjson_obj_size(data) > 10000) return false;
			unsigned count{};
			return pairs(data,
				[&](Json, Json row)
				{
					auto listing = seller(row);
					if (!token(listing.id) || listing.account.empty()) return true;
					auto values = field(field(row, "listing"), "offers");
					if (yyjson_arr_size(values) > 1024) return false;
					if (!each(values,
							[&](Json entry)
							{
								auto* price = field(entry, "exchange");
								auto* item = field(entry, "item");
								ExchangeOffer offer;
								offer.receive = str(item, "currency", 128);
								offer.pay = str(price, "currency", 128);
								offer.amount = yyjson_get_num(field(price, "amount"));
								offer.lot = yyjson_get_num(field(item, "amount"));
								offer.stock = number(item, "stock");
								if (offer.amount > 0 && offer.amount <= 1e12 && offer.lot >= 1 &&
									offer.lot <= offer.stock && std::ranges::contains(query.have, offer.pay) &&
									std::ranges::contains(query.want, offer.receive))
								{
									if (++count > exchange_offer_limit) return false;
									offer.pay_text = str(price, "whisper", 512);
									offer.receive_text = str(item, "whisper", 512);
									listing.offers.push_back(std::move(offer));
								}
								return true;
							}))
						return false;
					if (listing.offers.empty()) return true;
					if (out.listings.size() >= 100) return false;
					out.listings.push_back(std::move(listing));
					return true;
				});
		}
	} // namespace

	Results results(Query const& query, std::string_view bytes)
	{
		Results out;
		auto& reply = out.reply;
		reply.league = query.reply.league;
		reply.status = "invalid_response";
		out.problem = "Malformed trade response";
		auto doc = document(bytes);
		if (!doc) return out;
		auto root = yyjson_doc_get_root(doc.get());
		// Unlike listing IDs, a search ID can encode the entire query. Keep it
		// opaque and safe in both a URL path and the fetch request's query string.
		auto url = std::string("https://www.pathofexile.com/trade2/") + (query.exchange ? "exchange" : "search") +
		           "/poe2/" + escape(reply.league) + "/";
		out.problem = "Invalid trade search ID";
		if (url.size() >= url_limit) return out;
		auto id = str(root, "id", url_limit - url.size());
		if (!token(id, url_limit - url.size())) return out;
		out.problem = "Invalid trade result count";
		if (!yyjson_is_uint(field(root, "total")) || yyjson_get_uint(field(root, "total")) > UINT32_MAX) return out;
		out.problem = "Invalid trade result list";
		auto data = field(root, "result");
		if (query.exchange)
		{
			if (!exchange(reply, data, query))
			{
				reply.listings.clear();
				return out;
			}
		}
		else
		{
			if (yyjson_arr_size(data) > 1000 || !each(data,
													[&](Json v)
													{
														auto key = string(v, 128);
														if (!token(key)) return false;
														out.ids.push_back(std::move(key));
														return true;
													}))
				return out;
			if (!out.ids.empty()) reply.next = 0;
		}
		out.problem = {};
		reply.status.clear();
		reply.search_id = id;
		reply.total = number(root, "total");
		reply.url = std::move(url) + id;
		return out;
	}

	std::vector<Listing> listings(std::string_view bytes, bool& valid)
	{
		std::vector<Listing> out;
		valid = false;
		auto doc = document(bytes);
		if (!doc) return out;
		auto rows = field(yyjson_doc_get_root(doc.get()), "result");
		if (yyjson_arr_size(rows) > 10) return out;
		valid = each(rows,
			[&](Json src)
			{
				auto row = seller(src);
				auto price = field(field(src, "listing"), "price");
				row.amount = yyjson_get_num(field(price, "amount"));
				row.currency = str(price, "currency");
				if (!token(row.id) || row.account.empty() || !(row.amount > 0 && row.amount <= 1e12) ||
					!token(row.currency) || !yyjson_is_obj(field(src, "item")))
					return true;
				preview(row, field(src, "item"));
				out.push_back(std::move(row));
				return true;
			});
		return out;
	}
} // namespace retinue::service::trade
