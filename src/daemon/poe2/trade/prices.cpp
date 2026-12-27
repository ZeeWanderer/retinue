module;
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.poe2.trade.service;
import retinue.operations;
import retinue.document;
import :json_p;

namespace retinue::service::trade
{
	// The provider's league key folds UTF-16 units using JavaScript signed XOR
	// and floating point multiplication. Wrapping integer FNV gives different IDs.
	std::string history_path(std::string_view league)
	{
		std::uint32_t hash = 0x811c9dc5;
		auto unit = [&](std::uint32_t u)
		{
			auto signed_value = std::bit_cast<std::int32_t>(hash ^ u);
			hash = std::uint32_t(std::int64_t(double(signed_value) * 0x1000193));
		};
		while (!league.empty())
		{
			auto c = std::uint8_t(league.front());
			league.remove_prefix(1);
			unsigned rest = c >= 240 ? 3 : c >= 224 ? 2 : c >= 192 ? 1 : 0;
			if (league.size() < rest) return {};
			std::uint32_t cp = rest ? c & (127 >> (rest + 1)) : c;
			for (unsigned i = 0; i < rest; ++i)
			{
				cp = (cp << 6) | (league.front() & 63);
				league.remove_prefix(1);
			}
			if (cp < 0x10000) unit(cp);
			else
			{
				cp -= 0x10000;
				unit(0xd800 + (cp >> 10));
				unit(0xdc00 + (cp & 1023));
			}
		}
		return std::format("/cx2/v2/{:08x}/priceoverview.json", hash);
	}

	namespace
	{
		using json::Object;
		struct Sample
		{
			double price, stock;
		};
		using Points = std::map<std::uint64_t, Sample>;
		Points series(Json data, Json times, std::uint64_t now)
		{
			Points points;
			if (yyjson_arr_size(data) > 4096) return {};
			each(data,
				[&](Json row)
				{
					auto index = yyjson_arr_get_first(row);
					if (yyjson_arr_size(row) != 3 || !yyjson_is_uint(index)) return true;
					auto time = yyjson_get_uint(yyjson_arr_get(times, yyjson_get_uint(index)));
					auto price = yyjson_get_num(yyjson_arr_get(row, 1));
					auto stock = yyjson_get_num(yyjson_arr_get_last(row));
					if (time <= now && now - time <= 604800000 && price > 0 && price <= 1e12 && stock > 0)
						points.emplace(time, Sample{price, stock});
					return true;
				});
			return points;
		}

		constexpr std::array<std::string_view, 4> quotes{"exalted", "chaos", "annul", "divine"};

		struct Overview
		{
			Json prices;
			Json times;
			std::uint64_t now;

			Points samples(std::string const& id, std::string const& currency) const
			{
				auto read = [&](char const* name)
				{
					return series(field(field(prices, name), currency.c_str()), times, now);
				};
				auto points = read(id.c_str());
				static const std::map<std::string_view, char const*> shards{{"transmutation-shard", "transmute"},
					{"chance-shard", "chance"}, {"regal-shard", "regal"}, {"artificers-shard", "artificers"}};
				auto item = shards.find(id);
				if (item == shards.end() || points.empty()) return points;
				// Reject shard quotes worth more than the whole orb at that instant.
				bool same = currency == item->second;
				auto parent = same ? Points{} : read(item->second);
				std::erase_if(points,
					[&](auto& point)
					{
						if (same) return point.second.price > 1;
						auto it = parent.find(point.first);
						return it == parent.end() || point.second.price > it->second.price;
					});
				return points;
			}
		};

		void convert_rates(Reply& reply, Prices const& input, Index const& catalog, Overview const& data)
		{
			auto resolve = [&](std::string const& label) -> std::string
			{
				if (std::ranges::find(quotes, label) != quotes.end() || catalog.by_id.contains(label)) return label;
				auto match = catalog.matches.find(label);
				if (match == catalog.matches.end() || match->second.size() != 1) return {};
				return catalog.entries[match->second.front()].id;
			};
			auto quote = resolve(input.quote);
			if (quote.empty())
			{
				reply.status = "unknown_currency";
				return;
			}
			auto latest = [&](std::string const& id, std::string const& denomination)
			{
				auto points = data.samples(id, denomination);
				if (points.empty() || points.rbegin()->second.price < 1e-12) return 0.0;
				return points.rbegin()->second.price;
			};
			double bridge = latest("divine", "exalted");
			auto unit = [&](std::string const& id)
			{
				if (id == "exalted") return 1.0;
				if (id == "divine") return bridge;
				double direct = latest(id, "exalted");
				if (direct || !bridge) return direct;
				return latest(id, "divine") * bridge;
			};
			double denominator = unit(quote);
			for (auto& label : input.instruments)
			{
				auto id = resolve(label);
				if (id.empty()) continue;
				if (id == quote) reply.rates.push_back({label, 1});
				else if (denominator)
				{
					if (auto n = unit(id)) reply.rates.push_back({label, n / denominator});
				}
			}
			reply.status.clear();
		}

		struct DisplayStat
		{
			std::string text;
			std::vector<double> values;
			std::vector<unsigned> affixes;
			std::string_view id;

			bool merge(Modifier const& row, Index const& stats)
			{
				if (values.size() != row.rolls.size()) return false;
				if (values.empty()) return !row.value;
				auto it = stats.by_id.find(id.substr(0, id.find(',')));
				if (it == stats.by_id.end()) return false;
				std::string_view pattern = stats.entries[it->second].label;
				if (pattern.ends_with(" (Local)")) pattern.remove_suffix(8);
				text.clear();
				for (unsigned i = 0; i < values.size(); ++i)
				{
					auto pos = pattern.find('#');
					if (pos == pattern.npos) return false;
					values[i] += row.rolls[i].value;
					if (std::abs(values[i]) > 1e9) return false;
					auto fixed = pattern.substr(0, pos);
					if (values[i] < 0 && fixed.ends_with('+')) fixed.remove_suffix(1);
					text += fixed;
					text += std::format("{:.12g}", values[i]);
					pattern.remove_prefix(pos + 1);
				}
				text += pattern;
				return !pattern.contains('#');
			}
		};

		bool write_mods(Object record, Item const& item, Index const& stats)
		{
			auto extended = record.object("extended");
			auto hashes = extended.object("hashes");
			auto mods = extended.object("mods");
			for (auto section :
				{"explicit", "implicit", "fractured", "crafted", "enchant", "rune", "desecrated", "mutated"})
			{
				std::map<unsigned, std::vector<Modifier const*>> groups;
				for (auto& row : item.modifiers)
					if (std::string_view(section) == (row.section == "augment" ? "rune" : row.section))
						groups[row.group].push_back(&row);
				if (groups.empty()) continue;
				auto key = std::string(section) + "Mods";
				auto list = yyjson_mut_arr(record.doc());
				yyjson_mut_obj_add(record.node, yyjson_mut_strcpy(record.doc(), key.c_str()), list);
				auto data = mods.array(section);
				auto ids = hashes.array(section);
				// Display order and affix indices are independent. Unresolved text
				// has no magnitude, and repeated stats refer to every contributing affix.
				std::vector<DisplayStat> lines;
				std::map<std::string_view, unsigned> by_id;
				unsigned idx{};
				for (auto& [_, rows] : groups)
				{
					yyjson_mut_val* values = nullptr;
					for (auto* row : rows)
					{
						auto text = prediction_line(row->text);
						if (!text) return false;
						bool identified = !row->id.empty() && row->resolution == "resolved";
						auto index = unsigned(lines.size());
						if (identified) index = by_id.try_emplace(row->id, index).first->second;
						if (index == lines.size())
						{
							auto& line = lines.emplace_back();
							line.text = std::move(*text);
							if (identified)
							{
								line.id = row->id;
								for (auto& roll : row->rolls) line.values.push_back(roll.value);
							}
						}
						else if (!lines[index].merge(*row, stats)) return false;
						if (!identified) continue;
						if (!values) values = mods.add(data).array("magnitudes");
						auto& refs = lines[index].affixes;
						if (refs.empty() || refs.back() != idx) refs.push_back(idx);
						auto emit = [&](std::optional<double> n)
						{
							auto value = mods.add(values);
							value.text("hash", row->id);
							bool inverse = row->text.contains(" reduced ") && row->value && *row->value < 0;
							if (inverse) value.text("mod", "negate");
							if (n) yyjson_mut_obj_add_real(value.doc(), value.node, "value", inverse ? -*n : *n);
						};
						if (row->rolls.empty()) emit(row->value);
						else
							for (auto& roll : row->rolls) emit(roll.value);
					}
					if (values) ++idx;
				}
				for (auto& line : lines)
				{
					yyjson_mut_arr_add_strcpy(record.doc(), list, line.text.c_str());
					if (line.id.empty()) continue;
					auto pair = yyjson_mut_arr(record.doc());
					yyjson_mut_arr_add_strncpy(record.doc(), pair, line.id.data(), line.id.size());
					auto refs = yyjson_mut_arr(record.doc());
					for (auto id : line.affixes) yyjson_mut_arr_add_uint(record.doc(), refs, id);
					yyjson_mut_arr_append(pair, refs);
					yyjson_mut_arr_append(ids, pair);
				}
			}
			return true;
		}

		void write_properties(Object record, Item const& item)
		{
			static const std::map<std::string, unsigned> types{{"Quality", 6}, {"Physical Damage", 9},
				{"Elemental Damage", 10}, {"Chaos Damage", 11}, {"Critical Hit Chance", 12},
				{"Critical Strike Chance", 12}, {"Attacks per Second", 13}, {"Weapon Range", 14}, {"Block Chance", 15},
				{"Block chance", 15}, {"Armour", 16}, {"Evasion Rating", 17}, {"Energy Shield", 18}, {"Spirit", 25},
				{"Ward", 54}, {"Runic Ward", 54}, {"Reload Time", 97}};
			auto list = record.array("properties");
			for (auto& prop : item.properties)
			{
				auto& line = prop.text;
				auto colon = line.find(": ");
				if (colon == line.npos) continue;
				auto it = types.find(line.substr(0, colon));
				if (it == types.end()) continue;
				auto row = record.add(list);
				row.number("type", it->second);
				row.number("displayMode", 0);
				auto values = row.array("values");
				auto text = line.substr(colon + 2);
				bool augmented = !prop.values.empty() && prop.values.front().kind == 1;
				while (!text.empty())
				{
					auto comma = text.find(',');
					auto pair = yyjson_mut_arr(record.doc());
					yyjson_mut_arr_add_strcpy(record.doc(), pair, clean(text.substr(0, comma)).c_str());
					yyjson_mut_arr_add_uint(record.doc(), pair, augmented);
					yyjson_mut_arr_append(values, pair);
					if (comma == text.npos) break;
					text.erase(0, comma + 1);
				}
			}
		}

		void price_factors(Price& price, Json features, std::span<Modifier const> rows)
		{
			if (rows.empty() || yyjson_arr_size(features) > 128) return;
			static const std::map<unsigned, std::string_view> properties{{6, "quality"}, {9, "pdps"}, {10, "edps"},
				{12, "crit"}, {13, "aps"}, {15, "block"}, {16, "ar"}, {17, "ev"}, {18, "es"}, {25, "spirit"},
				{54, "ward"}, {97, "reload_time"}};
			std::set<std::string_view> editable;
			for (auto& row : rows)
				if (row.resolution == "resolved" && !row.id.empty()) editable.insert(row.id);
			// Resolve model inputs back to this item's actual editable rows before
			// ranking. Several stats may contribute to the same displayed property.
			std::vector<std::pair<double, std::string_view>> ranked;
			each(features,
				[&](Json feature)
				{
					auto effect = yyjson_get_num(field(feature, "log_price_effect"));
					if (!std::isfinite(effect) || effect == 0) return true;
					if (str(feature, "kind") == "property")
					{
						auto it = properties.find(number(feature, "property_type"));
						if (it == properties.end()) return true;
						auto id = editable.find("property." + std::string(it->second));
						if (id != editable.end()) ranked.emplace_back(effect, *id);
						return true;
					}
					std::set<std::string> ids;
					auto stats = field(feature, "stat_ids");
					if (yyjson_arr_size(stats) <= 64)
						each(stats,
							[&](Json value)
							{
								auto id = string(value, 512);
								if (!id.empty()) ids.emplace(std::move(id));
								return true;
							});
					auto key = str(feature, "key", 517);
					std::string_view rest = key;
					std::set<std::string_view> keys;
					if (rest.starts_with("stat:"))
					{
						rest.remove_prefix(5);
						while (!rest.empty())
						{
							auto end = rest.find(',');
							if (end) keys.insert(rest.substr(0, end));
							if (end == rest.npos) break;
							rest.remove_prefix(end + 1);
						}
					}
					for (auto& row : rows)
					{
						if (!editable.contains(row.id) || row.section == "augment" || row.section == "rune") continue;
						bool match = ids.contains(row.id);
						std::string_view alternatives = row.id;
						while (!match && !alternatives.empty())
						{
							auto comma = alternatives.find(',');
							auto id = alternatives.substr(0, comma);
							auto sep = id.rfind(".stat_");
							match =
								ids.contains(std::string(id)) || keys.contains(id.substr(sep == id.npos ? 0 : sep + 6));
							if (comma == alternatives.npos) break;
							alternatives.remove_prefix(comma + 1);
						}
						if (!match) continue;
						auto target =
							std::ranges::find_if(row.merged_into, [&](auto& id) { return editable.contains(id); });
						ranked.emplace_back(effect, target == row.merged_into.end() ? row.id : *target);
					}
					return true;
				});
			std::ranges::sort(ranked, [](auto a, auto b) { return std::abs(a.first) > std::abs(b.first); });
			for (auto [effect, id] : ranked)
			{
				auto& list = effect > 0 ? price.suggested : price.lowering;
				if (list.size() < (effect > 0 ? 6u : 3u) && !std::ranges::contains(list, id)) list.emplace_back(id);
			}
		}
	} // namespace

	std::optional<unsigned> prediction_frame(Item const& item)
	{
		constexpr std::array<std::string_view, 4> types{"Normal", "Magic", "Rare", "Unique"};
		auto frame = std::ranges::find(types, item.rarity);
		if (item.category.empty() || !item.unavailable.empty() ||
			std::ranges::contains(item.conditions, "Unidentified") || frame == types.end())
			return {};
		constexpr std::array<std::string_view, 11> sections{"explicit", "implicit", "fractured", "crafted", "enchant",
			"rune", "augment", "desecrated", "mutated", "property", "pseudo"};
		for (auto& row : item.modifiers)
			if (!std::ranges::contains(sections, row.section)) return {};
		return unsigned(frame - types.begin());
	}

	std::string prediction(Item const& item, Index const& stats, std::string const& league, bool details)
	{
		auto frame = prediction_frame(item);
		if (!frame) return {};
		auto has = [&](std::string_view key)
		{
			return std::ranges::contains(item.conditions, key);
		};
		json::Document doc;
		Object body{doc, doc.root};
		body.text("gameId", "poe2");
		body.text("leagueId", league);
		if (details) body.flag("includeQueryFeatures", true);
		auto record = body.add(body.array("items"));
		record.text("name", item.name);
		record.text("nameAlt", "");
		for (auto key : {"typeLine", "baseType", "type"}) record.text(key, item.base);
		record.text("category", item.category);
		record.number("frameType", *frame);
		record.text("frameTypeId", item.rarity);
		record.text("rarity", item.rarity);
		record.number("ilvl", item.level);
		record.number("itemLevel", item.level);
		record.flag("identified", true);
		record.flag("corrupted", has("Corrupted") || has("Twice Corrupted"));
		record.flag("split", has("Split"));
		record.flag("mirrored", has("Mirrored"));
		record.flag("sanctified", has("Sanctified"));
		if (has("Cultivated Vaal Unique")) record.flag("mutated", true);
		if (!write_mods(record, item, stats)) return {};
		write_properties(record, item);
		return doc.encode().value_or("");
	}

	void estimate(Reply& reply, std::string_view bytes, std::span<Modifier const> rows)
	{
		reply.status = "invalid_response";
		auto doc = document(bytes);
		if (!doc) return;
		auto list = field(yyjson_doc_get_root(doc.get()), "results");
		if (yyjson_arr_size(list) != 1) return;
		auto row = yyjson_arr_get_first(list);
		auto error = field(row, "error_code");
		if (yyjson_is_true(error) || !string(error).empty() || yyjson_get_num(error) != 0)
		{
			reply.status = "ineligible";
			return;
		}
		auto amount = field(row, "predicted_price");
		if (!yyjson_is_num(amount) || !(yyjson_get_num(amount) >= 0 && yyjson_get_num(amount) <= 1e12)) return;
		Price price;
		price.currency = "exalted";
		price.value = yyjson_get_num(amount);
		auto low = field(row, "predicted_price_low");
		auto high = field(row, "predicted_price_high");
		if (yyjson_is_num(low) && yyjson_is_num(high) && yyjson_get_num(low) >= 0 &&
			yyjson_get_num(low) <= yyjson_get_num(high) && yyjson_get_num(high) <= 1e12)
		{
			price.low = yyjson_get_num(low);
			price.high = yyjson_get_num(high);
			auto confidence = field(row, "predicted_price_confidence");
			if (yyjson_is_num(confidence) && yyjson_get_num(confidence) >= 0 && yyjson_get_num(confidence) <= 100)
				price.confidence = yyjson_get_num(confidence);
		}
		price_factors(price, field(row, "query_features"), rows);
		reply.prices.push_back(std::move(price));
		reply.status.clear();
	}

	void price_rows(Reply& reply, Prices const& input, std::string_view bytes, Index const* catalog)
	{
		using namespace std::chrono;
		auto now = std::uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
		reply.status = "invalid_response";
		auto doc = document(bytes);
		if (!doc) return;
		auto data = yyjson_doc_get_root(doc.get());
		auto* src = field(data, "sourceLeague");
		if (src && !yyjson_is_null(src) && (!yyjson_is_str(src) || yyjson_get_len(src) > 256)) return;
		auto source = str(data, "sourceLeague");
		if (source.empty() && yyjson_get_len(src)) return;
		if (!source.empty() && source != reply.league)
		{
			reply.status = "different_league";
			return;
		}
		auto prices = field(data, "prices");
		auto times = field(data, "timestamps");
		if (!yyjson_is_obj(prices) || !yyjson_is_arr(times) || yyjson_arr_size(times) > 4096 ||
			yyjson_obj_size(prices) > 8192)
			return;
		auto updated = yyjson_get_uint(field(data, "updatedAt"));
		reply.stale = !updated || (updated < now && now - updated > 3600000);
		Overview feed{prices, times, now};
		if (input.rates)
		{
			if (catalog) convert_rates(reply, input, *catalog, feed);
			return;
		}
		for (auto& id : input.instruments)
		{
			if (!token(id)) continue;
			std::map<std::string, Points> series;
			std::map<std::uint64_t, double> stock;
			for (auto quote : quotes)
			{
				if (quote == id) continue;
				auto currency = std::string(quote);
				auto& points = series[currency];
				points = feed.samples(id, currency);
				for (auto& [time, value] : points) stock[time] = std::max(stock[time], value.stock);
			}
			Price result;
			std::tuple<std::uint64_t, bool, double> best{};
			for (auto& [currency, values] : series)
			{
				std::erase_if(
					values, [&](auto& it) { return it.second.stock < 3 && it.second.stock < stock[it.first]; });
				if (values.empty()) continue;
				auto& [time, latest] = *values.rbegin();
				auto score = std::tuple{time, currency == input.quote, latest.stock};
				if (score <= best) continue;
				best = score;
				result.id = id;
				result.value = latest.price;
				result.currency = currency;
				result.history.clear();
				result.timestamps.clear();
				for (auto& [timestamp, point] : values)
				{
					result.history.push_back(point.price);
					result.timestamps.push_back(timestamp);
				}
			}
			if (!result.id.empty()) reply.prices.push_back(std::move(result));
		}
		reply.status.clear();
	}
} // namespace retinue::service::trade
