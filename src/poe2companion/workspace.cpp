module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <re2/re2.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.poe2.companion.workspace;
import :document_p;
import retinue.settings;

namespace retinue::poe2::companion
{
	namespace
	{
		using namespace document;

		constexpr std::array bindings{"evaluate", "inspect", "market", "notes", "stash", "commands", "trade_switch",
			"trade_previous", "trade_next", "trade_discard", "trade_locate", "trade_finish", "trade_wait",
			"trade_invite", "trade_visit", "trade_request", "trade_gone"};
		constexpr std::array tip_keys{"inventory", "waystone", "market", "price", "dps"};
		constexpr std::array preset_keys{"stash", "commands"};
		constexpr std::array window_keys{std::pair{Panel::evaluate, "evaluate"}, std::pair{Panel::inspect, "inspect"},
			std::pair{Panel::market, "market"}, std::pair{Panel::settings, "settings"}, std::pair{Panel::mini, "mini"},
			std::pair{Panel::recap_mini, "afk_mini"}, std::pair{Panel::recap_full, "afk_full"},
			std::pair{Panel::notebook, "notes"}, std::pair{Panel::stash, "stash"},
			std::pair{Panel::commands, "commands"}};
		constexpr std::array profile_keys{"nomods", "fuzzy", "bases", "allmods"};

		std::optional<ProfileId> profile_id(Value* source)
		{
			auto name = text(source);
			for (unsigned i = 0; i < profile_keys.size(); ++i)
				if (name == profile_keys[i]) return ProfileId{Profile(i)};
			auto id = yyjson_get_uint(get(source, "Custom"));
			if (!id || id > UINT32_MAX) return {};
			return ProfileId{Profile::custom, unsigned(id)};
		}

		bool read_profiles(Profiles& target, Value* source)
		{
			Profiles result;
			auto next = yyjson_get_uint(get(source, "next_id"));
			if (!next || next > UINT32_MAX) return false;
			result.next_id = unsigned(next);
			result.show_hidden = flag(source, "show_hidden");
			result.rules.clear();
			if (!array(get(source, "rules"),
					[&](Value* row)
					{
						auto key = profile_id(get(row, "id"));
						if (!key || result.rules.size() == 12) return false;
						auto& rule = result.rules.emplace_back();
						rule.key = *key;
						if (auto* builtin = target.find(*key)) rule = *builtin;
						else
						{
							rule.name = field(row, "name");
							rule.copy = flag(row, "copy");
							auto* low = get(row, "lower");
							auto* high = get(row, "upper");
							if (!yyjson_is_int(low) || !yyjson_is_int(high) || std::abs(yyjson_get_num(low)) > 50 ||
								std::abs(yyjson_get_num(high)) > 50)
								return false;
							rule.lower = int(yyjson_get_sint(low));
							rule.upper = int(yyjson_get_sint(high));
							if (!array(get(row, "sections"),
									[&](Value* type)
									{
										rule.types.push_back(text(type));
										return rule.types.size() <= sections.size();
									}))
								return false;
						}
						rule.applies.fill(false);
						return array(get(row, "categories"),
							[&](Value* entry)
							{
								auto name = text(entry);
								auto index = Profiles::category(name);
								if (categories[index] != name || rule.applies[index]) return false;
								rule.applies[index] = true;
								return true;
							});
					}))
				return false;
			unsigned count = 0;
			if (!array(get(source, "defaults"),
					[&](Value* entry)
					{
						auto key = profile_id(entry);
						if (!key || count == result.defaults.size()) return false;
						result.defaults[count++] = *key;
						return true;
					}) ||
				count != result.defaults.size() || !result.problem().empty())
				return false;
			target = std::move(result);
			return true;
		}

		Node* write_profile_id(Writer& writer, ProfileId key)
		{
			if (key.kind != Profile::custom) return yyjson_mut_str(writer.doc, profile_keys[unsigned(key.kind)]);
			auto* value = writer.object(nullptr);
			writer.set(value, "Custom", yyjson_mut_uint(writer.doc, key.id));
			return value;
		}

		void write_profiles(Writer& writer, Node* node, Value* original, Profiles const& book)
		{
			auto* source = get(original, "profiles");
			auto* result = writer.object(source);
			auto* rules = writer.list(result, "rules");
			for (auto& rule : book.rules)
			{
				Value* prior = nullptr;
				array(get(source, "rules"),
					[&](Value* entry)
					{
						if (profile_id(get(entry, "id")) != rule.key) return true;
						prior = entry;
						return false;
					});
				auto* row = writer.object(prior);
				yyjson_mut_arr_append(rules, row);
				writer.set(row, "id", write_profile_id(writer, rule.key));
				writer.set(row, "name", rule.custom() ? rule.name : "");
				writer.flag(row, "copy", rule.copy);
				writer.set(row, "lower", yyjson_mut_sint(writer.doc, rule.lower));
				writer.set(row, "upper", yyjson_mut_sint(writer.doc, rule.upper));
				auto* types = writer.list(row, "sections");
				for (auto& type : rule.types) yyjson_mut_arr_add_str(writer.doc, types, type.c_str());
				auto* matches = writer.list(row, "categories");
				for (unsigned i = 0; i < categories.size(); ++i)
					if (rule.applies[i]) yyjson_mut_arr_add_str(writer.doc, matches, categories[i]);
			}
			auto* defaults = writer.list(result, "defaults");
			for (auto key : book.defaults) yyjson_mut_arr_append(defaults, write_profile_id(writer, key));
			writer.flag(result, "show_hidden", book.show_hidden);
			writer.set(result, "next_id", yyjson_mut_uint(writer.doc, book.next_id));
			writer.set(node, "profiles", result);
		}

		constexpr std::array reply_keys{"quick", "incoming", "outgoing"};

		void read_offers(Settings& value, Value* root)
		{
			auto* options = get(root, "trade_offers");
			value.offers = flag(options, "enabled");
			value.outgoing = flag(options, "outgoing", true);
			auto& w = value.inbox;
			auto percentage = [](Value* src, char const* name, unsigned fallback, unsigned floor)
			{
				auto* n = get(src, name);
				return yyjson_is_uint(n) ? unsigned(std::clamp<std::uint64_t>(yyjson_get_uint(n), floor, 100)) :
				                           fallback;
			};
			w.collapse = flag(options, "collapse", true);
			w.party = flag(options, "copy_party_on_done");
			w.request_volume = percentage(options, "request_volume", 75, 0);
			w.arrival_volume = percentage(options, "arrival_volume", 75, 0);
			w.request_sound = flag(options, "request_sound", true);
			w.arrival_sound = flag(options, "arrival_sound", true);
			auto* window = get(options, "window");
			auto visibility = field(window, "visibility");
			if (visibility == "always" || visibility == "hidden") w.visibility = visibility;
			w.compact = flag(window, "compact");
			w.pinned = flag(window, "pinned");
			w.bottom_up = flag(window, "bottom_up");
			w.opacity = percentage(window, "opacity", 60, 30);
			w.height = percentage(window, "height", 30, 30);
			auto* pos = get(window, "position");
			if (yyjson_arr_size(pos) == 2)
			{
				auto* x = yyjson_arr_get(pos, 0);
				auto* y = yyjson_arr_get(pos, 1);
				if (yyjson_is_uint(x) && yyjson_is_uint(y) && yyjson_get_uint(x) <= 65535 &&
					yyjson_get_uint(y) <= 65535)
					w.position = std::array{unsigned(yyjson_get_uint(x)), unsigned(yyjson_get_uint(y))};
			}
			Replies replies;
			for (unsigned i = 0; i < reply_keys.size(); ++i)
			{
				auto* list = get(get(root, "trade_replies"), reply_keys[i]);
				if (!list) continue;
				auto& lines = replies.groups[i];
				lines.clear();
				if (!array(list,
						[&](Value* s)
						{
							if (!yyjson_is_str(s) || lines.size() >= 8 || yyjson_get_len(s) > 1024) return false;
							lines.push_back(text(s));
							return true;
						}))
					return;
			}
			if (replies.valid()) value.replies = std::move(replies);
		}

		void write_offers(Writer& out, Node* node, Value* original, Settings const& value, Settings const& previous)
		{
			auto* source = get(original, "trade_offers");
			auto* options = out.object(source);
			out.flag(options, "enabled", value.offers);
			out.flag(options, "outgoing", value.outgoing);
			auto& w = value.inbox;
			if (w != previous.inbox)
			{
				out.flag(options, "collapse", w.collapse);
				out.flag(options, "copy_party_on_done", w.party);
				out.flag(options, "request_sound", w.request_sound);
				out.flag(options, "arrival_sound", w.arrival_sound);
				out.set(options, "request_volume", yyjson_mut_uint(out.doc, w.request_volume));
				out.set(options, "arrival_volume", yyjson_mut_uint(out.doc, w.arrival_volume));
				auto* window = out.object(get(source, "window"));
				out.set(window, "visibility", w.visibility);
				out.flag(window, "compact", w.compact);
				out.flag(window, "bottom_up", w.bottom_up);
				out.flag(window, "pinned", w.pinned);
				out.set(window, "opacity", yyjson_mut_uint(out.doc, w.opacity));
				out.set(window, "height", yyjson_mut_uint(out.doc, w.height));
				if (w.position)
				{
					auto* pos = out.list(window, "position");
					for (auto n : *w.position) yyjson_mut_arr_add_uint(out.doc, pos, n);
				}
				else out.set(window, "position", yyjson_mut_null(out.doc));
				out.set(options, "window", window);
			}
			out.set(node, "trade_offers", options);
			if (value.replies == previous.replies) return;
			auto* replies = out.object(get(original, "trade_replies"));
			for (unsigned i = 0; i < reply_keys.size(); ++i)
			{
				auto* list = out.list(replies, reply_keys[i]);
				for (auto& line : value.replies.groups[i])
					yyjson_mut_arr_add_strncpy(out.doc, list, line.data(), line.size());
			}
			out.set(node, "trade_replies", replies);
		}

		constexpr std::array search_keys{std::pair{SearchOption::price, "searchPriceDefaultValue"},
			std::pair{SearchOption::listed, "searchIndexedDefaultValue"},
			std::pair{SearchOption::status, "searchStatusDefaultValue2"}};

		SearchDefaults read_defaults(Value* config, Panel owner)
		{
			SearchDefaults result;
			for (auto [option, key] : search_keys)
			{
				if (owner == Panel::market && option == SearchOption::listed) continue;
				auto id = field(config, key);
				if (std::ranges::contains(search_choices(option), std::string_view(id), &SearchChoice::id))
					result.value(option) = std::move(id);
			}
			return result;
		}

		void preferences(Settings& value, Value* root)
		{
			value.league = field(root, "league");
			value.status = field(root, "status", "securable");
			if (value.status.empty()) value.status = "securable";
			value.evaluate_defaults = read_defaults(get(root, "evaluateConfig"), Panel::evaluate);
			value.market_defaults = read_defaults(get(root, "marketConfig"), Panel::market);
			value.alerts = field(root, "market_alerts", "off");
			if (value.alerts != "sound" && value.alerts != "silent") value.alerts = "off";
			value.language = field(root, "trade_language", "english");
			value.recap = field(root, "afk_recap", "off");
			if (auto* scale = get(root, "scale"); yyjson_is_num(scale))
				value.scale = std::clamp(yyjson_get_num(scale), .75, 2.);
			value.xp = flag(root, "show_xp");
			value.mini = flag(root, "show_mini");
			value.area_log = flag(root, "area_log");
			value.corner = flag(root, "corner_button");
			value.wheel = flag(root, "note_wheel");
			value.stash_wheel = flag(get(root, "presets"), "stash_wheel");
			value.command_wheel = flag(get(root, "presets"), "command_wheel");
			auto* windows = get(root, "window_positions");
			for (auto [panel, key] : window_keys)
			{
				auto* point = get(windows, key);
				if (!yyjson_is_arr(point) || yyjson_arr_size(point) != 2) continue;
				auto* x = yyjson_arr_get(point, 0);
				auto* y = yyjson_arr_get(point, 1);
				if (!yyjson_is_num(x) || !yyjson_is_num(y)) continue;
				double left = yyjson_get_num(x), top = yyjson_get_num(y);
				if (std::isfinite(left) && std::isfinite(top)) value.windows[panel] = {left, top};
			}
			read_offers(value, root);
			if (auto* tips = get(root, "tips"); yyjson_is_obj(tips))
			{
				auto& seen = value.tips.emplace();
				for (unsigned i = 0; i < seen.size(); ++i) seen[i] = flag(tips, tip_keys[i]);
			}
			for (auto section : preset_keys)
			{
				auto* rows = get(get(root, "presets"), section);
				unsigned index = 0;
				if (rows && !array(rows,
								[&](Value* row)
								{
									auto key = yyjson_get_uint(get(row, "key"));
									if (value.presets.size() >= 16 || key > 12) return false;
									value.presets.emplace_back(field(row, "name"), field(row, "text"), unsigned(key),
										section == preset_keys[0], index++);
									return true;
								}))
				{
					value.presets.clear();
					break;
				}
			}
			if (!value.preset_problem().empty()) value.presets.clear();
			auto defaults = value.keys;
			for (unsigned i = 0; i < value.keys.size(); ++i)
			{
				auto* data = get(get(root, "keys"), bindings[i]);
				if (!data) continue;
				auto symbol = yyjson_get_uint(get(data, "symbol"));
				if (symbol > UINT32_MAX)
				{
					value.keys = defaults;
					break;
				}
				value.keys[i] =
					canonical({std::uint32_t(symbol), flag(data, "control"), flag(data, "alt"), flag(data, "shift")});
			}
			for (unsigned i = 0; i < value.keys.size(); ++i)
				if (!value.key_problem(i, value.keys[i]).empty())
				{
					value.keys = defaults;
					break;
				}
			read_profiles(value.profiles, get(root, "profiles"));
			auto* warnings = get(root, "waystone_warnings");
			if (yyjson_is_obj(warnings))
			{
				value.warnings.clear();
				entries(warnings,
					[&](auto key, Value* rule)
					{
						Settings::Limit limit;
						if (auto* min = get(rule, "minimum"); yyjson_is_num(min)) limit.minimum = yyjson_get_num(min);
						else if (auto* max = get(rule, "maximum"); yyjson_is_num(max))
							limit.maximum = yyjson_get_num(max);
						else if (text(rule) != "any") return true;
						value.warnings.emplace(std::move(key), limit);
						return true;
					});
			}
		}

		void update(Writer& writer, Node* node, Value* original, Settings const& value)
		{
			writer.set(node, "league", value.league);
			writer.set(node, "status", value.status);
			writer.set(node, "market_alerts", value.alerts);
			writer.set(node, "trade_language", value.language);
			writer.set(node, "afk_recap", value.recap);
			writer.set(node, "scale", yyjson_mut_real(writer.doc, value.scale));
			writer.flag(node, "show_xp", value.xp);
			writer.flag(node, "show_mini", value.mini);
			writer.flag(node, "area_log", value.area_log);
			writer.flag(node, "corner_button", value.corner);
			writer.flag(node, "note_wheel", value.wheel);
			Settings previous;
			preferences(previous, original);
			auto defaults = [&](Panel owner, SearchDefaults const& next, SearchDefaults const& prior)
			{
				if (next == prior) return;
				auto* name = owner == Panel::evaluate ? "evaluateConfig" : "marketConfig";
				auto* config = writer.object(get(original, name));
				for (auto [option, key] : search_keys)
				{
					if (owner == Panel::market && option == SearchOption::listed) continue;
					auto& id = next.value(option);
					if (id == prior.value(option)) continue;
					if (id.empty()) yyjson_mut_obj_remove_key(config, key);
					else writer.set(config, key, id);
				}
				writer.set(node, name, config);
			};
			defaults(Panel::evaluate, value.evaluate_defaults, previous.evaluate_defaults);
			defaults(Panel::market, value.market_defaults, previous.market_defaults);
			if (previous.windows != value.windows)
			{
				auto* windows = writer.object(get(original, "window_positions"));
				for (auto [panel, key] : window_keys)
				{
					if (auto it = value.windows.find(panel); it != value.windows.end())
					{
						auto* point = writer.list(windows, key);
						for (double coordinate : it->second) yyjson_mut_arr_add_real(writer.doc, point, coordinate);
					}
					else if (previous.windows.contains(panel)) yyjson_mut_obj_remove_key(windows, key);
				}
				writer.set(node, "window_positions", windows);
			}
			write_offers(writer, node, original, value, previous);
			if (previous.profiles != value.profiles) write_profiles(writer, node, original, value.profiles);
			if (previous.keys != value.keys)
			{
				auto* prior = get(original, "keys");
				auto* keys = writer.object(prior);
				for (unsigned i = 0; i < bindings.size(); ++i)
				{
					auto key = value.keys[i];
					auto* row = writer.object(get(prior, bindings[i]));
					writer.set(row, "symbol", yyjson_mut_uint(writer.doc, key.symbol));
					writer.flag(row, "alt", key.alt);
					writer.flag(row, "control", key.control);
					writer.flag(row, "shift", key.shift);
					writer.set(keys, bindings[i], row);
				}
				writer.set(node, "keys", keys);
			}
			if (previous.tips != value.tips)
			{
				auto* tips = value.tips ? writer.object(get(original, "tips")) : yyjson_mut_null(writer.doc);
				if (value.tips)
					for (unsigned i = 0; i < tip_keys.size(); ++i) writer.flag(tips, tip_keys[i], (*value.tips)[i]);
				writer.set(node, "tips", tips);
			}
			// Equal visible rows may carry different extension fields in the original document.
			bool changed =
				previous.presets != value.presets || !std::ranges::equal(previous.presets, value.presets, {},
														 &Settings::Preset::original, &Settings::Preset::original);
			if (changed || previous.stash_wheel != value.stash_wheel || previous.command_wheel != value.command_wheel)
			{
				auto* prior = get(original, "presets");
				auto* presets = writer.object(prior);
				writer.flag(presets, "stash_wheel", value.stash_wheel);
				writer.flag(presets, "command_wheel", value.command_wheel);
				for (auto section : preset_keys)
				{
					if (!changed) break;
					auto* list = writer.list(presets, section);
					for (auto& p : value.presets)
						if (p.stash == (section == preset_keys[0]))
						{
							auto* old = p.original ? yyjson_arr_get(get(prior, section), *p.original) : nullptr;
							auto* row = writer.object(old);
							yyjson_mut_arr_append(list, row);
							writer.set(row, "name", p.name);
							writer.set(row, "text", p.value);
							writer.set(
								row, "key", p.key ? yyjson_mut_uint(writer.doc, p.key) : yyjson_mut_null(writer.doc));
						}
				}
				writer.set(node, "presets", presets);
			}
			if (previous.warnings != value.warnings)
			{
				auto* warnings = writer.object(get(original, "waystone_warnings"));
				for (auto& [family, limit] : previous.warnings)
					if (!value.warnings.contains(family)) yyjson_mut_obj_remove_key(warnings, family.c_str());
				for (auto& [family, limit] : value.warnings)
				{
					auto* rule = writer.object(nullptr);
					if (limit.minimum) writer.set(rule, "minimum", yyjson_mut_real(writer.doc, *limit.minimum));
					else if (limit.maximum) writer.set(rule, "maximum", yyjson_mut_real(writer.doc, *limit.maximum));
					else rule = yyjson_mut_str(writer.doc, "any");
					writer.set(warnings, family.c_str(), rule);
				}
				writer.set(node, "waystone_warnings", warnings);
			}
		}

		constexpr std::size_t notebook_limit = 4u << 20;

		Source parse_notebook(std::string const& bytes)
		{
			// Only extension fields contain numbers. Preserve even values that do not fit a double.
			return Source(yyjson_read(bytes.data(), bytes.size(), YYJSON_READ_NUMBER_AS_RAW), yyjson_doc_free);
		}

		Value* required_field(Value* object, char const* name)
		{
			// Like serde, reject duplicate known fields rather than choosing one to overwrite.
			Value* found = nullptr;
			auto iter = yyjson_obj_iter_with(object);
			while (auto* key = yyjson_obj_iter_next(&iter))
			{
				if (!yyjson_equals_str(key, name)) continue;
				if (found) return nullptr;
				found = yyjson_obj_iter_get_val(key);
			}
			return found;
		}

		bool note_list(std::vector<Note>& book, Value* root)
		{
			return array(required_field(root, "notes"),
				[&](Value* row)
				{
					auto* title = required_field(row, "title");
					auto* icon = required_field(row, "icon");
					auto* image = required_field(row, "image");
					auto* lines = required_field(row, "lines");
					if (!yyjson_is_str(title) || !yyjson_is_str(icon) || !yyjson_is_bool(image) ||
						yyjson_arr_size(lines) > Note::max_lines)
						return false;
					Note note{text(title), text(icon), {}, yyjson_get_bool(image), book.size()};
					if (!array(lines,
							[&](Value* line)
							{
								if (!yyjson_is_str(line) || yyjson_get_len(line) > Note::max_line_bytes) return false;
								note.lines.push_back(text(line));
								return true;
							}) ||
						!note.problem().empty())
						return false;
					book.push_back(std::move(note));
					return true;
				});
		}

		bool number(Value* input, std::optional<double>& result)
		{
			if (!input || yyjson_is_null(input)) return true;
			if (!yyjson_is_str(input)) return false;
			auto token = text(input);
			if (token.empty()) return true;
			double value{};
			auto end = token.data() + token.size();
			auto parsed = std::from_chars(token.data(), end, value);
			if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value)) return false;
			result = value;
			return true;
		}

		bool bounds(Value* input, trade::Bounds& out)
		{
			return number(get(input, "min"), out.min) && number(get(input, "max"), out.max);
		}

		bool legacy_conditions(Value* input, trade::Draft& out)
		{
			// The flat format stored filter keys, including identified=false for an unidentified item.
			static const std::map<std::string, std::string> flags{{"identified", "Unidentified"},
				{"modifiable", "Modifiable"}, {"mirrored", "Mirrored"}, {"split", "Split"},
				{"sanctified", "Sanctified"}, {"corrupted", "Corrupted"}, {"twice_corrupted", "Twice Corrupted"}};
			return array(input,
				[&](Value* id)
				{
					auto flag = flags.find(text(id));
					if (flag == flags.end() || std::ranges::contains(out.conditions, flag->second)) return false;
					out.conditions.push_back(flag->second);
					return true;
				});
		}

		// Old saved searches are player intent, not cached result handles. Keep
		// the source row intact if it cannot be translated without losing a filter.
		std::optional<trade::Draft> criteria(Value* source)
		{
			if (auto* current = get(source, "draft"))
			{
				auto parsed = service::search_document(stringify(current));
				return parsed ? std::optional(std::move(*parsed)) : std::nullopt;
			}
			trade::Draft out;
			out.status = field(source, "status");
			out.indexed = field(source, "indexed");
			out.currency = field(source, "currency");
			out.sort = field(source, "sort", "price");
			if (out.sort == "item_level") out.sort = "ilvl";
			if (out.sort == "required_level") out.sort = "lvl";
			if (out.sort == "sockets") out.sort = "gem_sockets";
			if (out.sort == "listed") out.sort = "indexed";
			out.descending = flag(source, "descending");
			out.rarity = field(source, "rarity");
			out.ungrouped = flag(source, "ungrouped");
			auto filter = [](Value* row, std::string id, trade::Group& group)
			{
				if (!yyjson_is_obj(row) || id.empty()) return false;
				trade::Filter f{std::move(id), {}, field(get(row, "option"), "id"), flag(row, "disabled")};
				if (!bounds(row, f.bounds)) return false;
				group.filters.push_back(std::move(f));
				return true;
			};
			if (auto* exchange = get(source, "exchange"))
			{
				auto currencies = [](Value* list, auto& output)
				{
					return array(list,
							   [&](Value* c)
							   {
								   output.push_back(field(c, "id"));
								   return !output.back().empty();
							   }) &&
					       !output.empty();
				};
				if (!currencies(get(exchange, "have"), out.have) || !currencies(get(exchange, "want"), out.want) ||
					!bounds(exchange, out.stock))
					return {};
				out.ungrouped = !flag(exchange, "collapse");
			}
			else if (auto* item = get(source, "item"))
			{
				out.base = field(item, "base");
				out.name = field(item, "name");
				if (out.base.empty() || !number(get(source, "min_price"), out.price.min) ||
					!number(get(source, "max_price"), out.price.max))
					return {};
				auto* level = get(source, "item_level");
				if (flag(level, "enabled") && !bounds(level, out.level)) return {};
				if (auto* stats = get(source, "stats");
					stats && !array(stats,
								 [&](Value* row)
								 {
									 trade::Group group{field(row, "mode", "and"), {}, {}};
									 for (auto& c : group.mode)
										 if (c >= 'A' && c <= 'Z') c += 32;
									 if (!bounds(row, group.count) ||
										 !array(get(row, "filters"), [&](Value* field_row)
											 { return filter(field_row, field(get(field_row, "stat"), "id"), group); }))
										 return false;
									 out.groups.push_back(std::move(group));
									 return true;
								 }))
					return {};
			}
			else
			{
				out.copied_item = field(source, "text");
				out.omit_base = !flag(source, "match_base", true);
				out.name = field(source, "variant");
				bool exchange_item = !field(source, "exchange_id").empty();
				if (!exchange_item && yyjson_is_null(get(source, "rarity"))) out.rarity = "any";
				auto* level = get(source, "level");
				if (out.copied_item.empty() || (flag(level, "enabled") && !bounds(level, out.level))) return {};
				trade::Group group{"and", {}, {}};
				bool stock = false;
				if (!entries(get(source, "filters"),
						[&](auto id, Value* value)
						{
							if (exchange_item && (id == "stock" || id == "property.stock"))
							{
								if (stock || !yyjson_is_obj(value)) return false;
								stock = true;
								return bounds(value, out.stock);
							}
							return filter(value, id, group);
						}))
					return {};
				if (!group.filters.empty()) out.groups.push_back(std::move(group));
				if (!legacy_conditions(get(source, "conditions"), out)) return {};
			}
			if (!service::search_document(out)) return {};
			return out;
		}

		bool library(Library& library, Value* original)
		{
			auto* list = original;
			if (yyjson_is_obj(original))
			{
				list = get(original, "entries");
				if (!array(get(original, "folders"),
						[&](Value* entry)
						{
							auto folder = text(entry);
							if (folder.empty() || std::ranges::find(library.folders, folder) != library.folders.end())
								return false;
							library.folders.push_back(std::move(folder));
							return true;
						}))
					return false;
				auto mapping = [&](char const* name, auto& target)
				{
					auto* rows = get(original, name);
					return !rows || entries(rows, [&](std::string const& key, Value* value)
										{ return yyjson_is_str(value) && target.emplace(key, text(value)).second; });
				};
				if (!mapping("parents", library.parents) || !mapping("colors", library.colors)) return false;
			}
			return array(list,
					   [&](Value* row)
					   {
						   if (!yyjson_is_obj(row) || library.entries.size() >= 1024 || field(row, "name").empty())
							   return false;
						   auto index = library.entries.size();
						   auto& saved = library.entries.emplace_back(
							   field(row, "name"), field(row, "folder"), field(row, "color"), criteria(row), index);
						   if (saved.draft && !saved.draft->copied_item.empty() && get(row, "base_type"))
						   {
							   auto& item = saved.item.emplace(field(row, "base_type"), field(row, "category"),
								   field(row, "exchange_id"), profile_id(get(row, "profile")));
							   // Flat Evaluate rows recorded Gem as item identity, not a trade rarity filter.
							   if (!get(row, "draft") && item.instrument.empty() && saved.draft->rarity == "gem")
							   {
								   item.legacy_gem = true;
								   saved.draft->rarity.clear();
							   }
						   }
						   return true;
					   }) &&
			       library.valid();
		}
	} // namespace

	std::string Note::problem() const
	{
		// After excluding Unicode controls, the remaining whitespace is exactly category Z.
		static const RE2 clean(R"([^\p{Cc}]*)");
		static const RE2 content(R"([^\p{Z}])");
		auto label = [](std::string_view value, int limit)
		{
			return RE2::FullMatch(value, clean) &&
			       std::ranges::count_if(value, [](unsigned char c) { return (c & 0xc0) != 0x80; }) <= limit;
		};
		if (!label(title, 64) || !RE2::PartialMatch(title, content)) return "Use a name of 1 to 64 characters";
		if (!label(icon, 3)) return "Use up to three characters for the wheel icon";
		if (lines.size() > max_lines) return "Notes support up to 512 lines";
		std::size_t bytes = 0;
		bool nonblank = false;
		for (auto& line : lines)
		{
			if (line.size() > max_line_bytes || line.size() > max_text_bytes - bytes)
				return "Notes support 4096 bytes per line and 64 KiB of text";
			if (!RE2::FullMatch(line, clean)) return "Remove control characters from the note";
			bytes += line.size();
			nonblank = nonblank || RE2::PartialMatch(line, content);
		}
		if (!nonblank) return "Add text or an image first";
		if (image && (lines.size() != 1 || !std::filesystem::path(lines.front()).is_absolute()))
			return "Use an absolute path to a local image";
		return {};
	}

	Result<Notebook> Notebook::read(std::filesystem::path const& path)
	{
		auto file = session::SettingsFile::open(path, notebook_limit);
		if (!file) return std::unexpected(file.error());
		Notebook book{std::move(*file), {}};
		if (auto& bytes = book.source.contents())
		{
			auto doc = parse_notebook(*bytes);
			if (!note_list(book.entries, yyjson_doc_get_root(doc.get())))
				return fail(Errc::invalid, "Cannot read notes.json");
		}
		return book;
	}

	void Workspace::accept_notes(Result<Notebook> book)
	{
		constexpr auto index = std::size_t(Document::notes);
		if (!book)
		{
			sources_[index].reset();
			notes.clear();
			issues[index] = book.error().operation;
			return;
		}
		// The displayed rows and their compare-before-replace bytes must advance together.
		sources_[index] = std::move(book->source);
		notes = std::move(book->entries);
		issues[index].clear();
	}

	Workspace Workspace::open(std::filesystem::path const& folder)
	{
		constexpr std::array names{"evaluate.json", "market.json"};
		Workspace out;
		out.notes_path = folder / "notes.json";
		out.accept_notes(Notebook::read(out.notes_path));
		for (std::size_t i = 0; i < names.size(); ++i)
		{
			auto file = session::SettingsFile::open(folder / names[i], 4u << 20);
			if (!file)
			{
				out.issues[i] = file.error().operation;
				continue;
			}
			if (auto& bytes = file->contents())
			{
				auto doc = document::parse(*bytes);
				auto* root = yyjson_doc_get_root(doc.get());
				bool ok;
				if (Document(i) == Document::settings)
				{
					if ((ok = yyjson_is_obj(root))) preferences(out.settings, root);
				}
				else if (!(ok = library(out.market, root))) out.market = {};
				if (!ok)
				{
					out.issues[i] = std::string("Cannot read ") + names[i];
					continue;
				}
			}
			else if (Document(i) == Document::settings) out.settings.tips = Completed{};
			out.sources_[i] = std::move(*file);
		}
		return out;
	}

	Status Workspace::save(Document target)
	{
		auto& source = sources_[std::size_t(target)];
		if (!source) return fail(Errc::invalid, "cannot overwrite an unreadable document");
		auto parse = target == Document::notes ? parse_notebook : document::parse;
		auto doc = source->contents() ? parse(*source->contents()) : document::Source(nullptr, yyjson_doc_free);
		auto* original = yyjson_doc_get_root(doc.get());
		document::Writer writer;
		auto* root = writer.object(original);
		if (target == Document::settings)
		{
			if (auto error = settings.profiles.problem(); !error.empty())
				return fail(Errc::invalid, "invalid profiles");
			if (auto error = settings.preset_problem(); !error.empty())
				return fail(Errc::invalid, "invalid keyboard preset");
			for (unsigned i = 0; i < settings.keys.size(); ++i)
				if (auto error = settings.key_problem(i, settings.keys[i]); !error.empty())
					return fail(Errc::invalid, "invalid shortcut");
			update(writer, root, original, settings);
		}
		if (target == Document::notes)
		{
			auto* array = source->contents() ? yyjson_mut_obj_get(root, "notes") : writer.list(root, "notes");
			if (!yyjson_mut_is_arr(array)) return fail(Errc::invalid, "invalid notebook");
			// Reattach the original rows in edit order, keeping their extension fields in linear time.
			std::vector<document::Node*> prior;
			while (auto* row = yyjson_mut_arr_remove_first(array)) prior.push_back(row);
			for (auto& note : notes)
			{
				if (!note.problem().empty()) return fail(Errc::invalid, "invalid note");
				if (note.original && (*note.original >= prior.size() || !prior[*note.original]))
					return fail(Errc::invalid, "stale note");
				auto* row = note.original ? std::exchange(prior[*note.original], nullptr) : yyjson_mut_obj(writer.doc);
				yyjson_mut_arr_append(array, row);
				writer.set(row, "title", note.title);
				writer.set(row, "icon", note.icon);
				writer.flag(row, "image", note.image);
				auto* lines = writer.list(row, "lines");
				for (auto& line : note.lines) yyjson_mut_arr_add_strncpy(writer.doc, lines, line.data(), line.size());
			}
		}
		if (target == Document::market)
		{
			auto* folders = writer.list(root, "folders");
			for (auto& name : market.folders) yyjson_mut_arr_add_strncpy(writer.doc, folders, name.data(), name.size());
			auto map = [&](char const* name, auto const& values)
			{
				auto* rows = yyjson_mut_obj(writer.doc);
				for (auto& [key, value] : values) writer.set(rows, key.c_str(), value);
				writer.set(root, name, rows);
			};
			map("parents", market.parents);
			map("colors", market.colors);
			auto* prior = yyjson_is_arr(original) ? original : get(original, "entries");
			auto* array = writer.list(root, "entries");
			for (auto& entry : market.entries)
			{
				if (entry.original)
				{
					auto* row = yyjson_arr_get(prior, *entry.original);
					if (!row) return fail(Errc::invalid, "stale saved search");
					auto* copy = writer.object(row);
					writer.set(copy, "name", entry.name);
					writer.set(copy, "folder", entry.folder);
					writer.set(copy, "color", entry.color);
					yyjson_mut_arr_append(array, copy);
				}
				else
				{
					if (!entry.draft) return fail(Errc::invalid, "missing saved search");
					auto bytes = service::search_document(*entry.draft);
					if (!bytes) return std::unexpected(bytes.error());
					auto draft = document::parse(*bytes);
					auto* row = yyjson_mut_arr_add_obj(writer.doc, array);
					writer.set(row, "name", entry.name);
					writer.set(row, "folder", entry.folder);
					writer.set(row, "color", entry.color);
					writer.set(row, "draft", writer.object(yyjson_doc_get_root(draft.get())));
					if (entry.item)
					{
						writer.set(row, "base_type", entry.item->base);
						writer.set(row, "category", entry.item->category);
						writer.set(row, "exchange_id", entry.item->instrument);
						if (entry.item->profile)
							writer.set(row, "profile", write_profile_id(writer, *entry.item->profile));
					}
				}
			}
		}
		auto data = writer.finish(root);
		if (!data) return std::unexpected(data.error());
		if (target == Document::notes && data->size() > notebook_limit)
			return fail(Errc::invalid, "Notebook exceeds 4 MiB");
		auto check = parse(*data);
		auto* stored = yyjson_doc_get_root(check.get());
		if (target == Document::settings)
		{
			Settings verified;
			preferences(verified, stored);
			if (verified != settings) return fail(Errc::invalid, "invalid settings");
		}
		if (target == Document::notes)
		{
			std::vector<Note> verified;
			auto same = [](Note const& a, Note const& b)
			{
				return a.title == b.title && a.icon == b.icon && a.image == b.image && a.lines == b.lines;
			};
			if (!note_list(verified, stored) || !std::ranges::equal(verified, notes, same))
				return fail(Errc::invalid, "invalid notebook");
		}
		if (target == Document::market)
		{
			Library verified;
			if (!library(verified, stored) || verified.entries.size() != market.entries.size())
				return fail(Errc::invalid, "invalid library");
		}
		auto result = source->replace(std::move(*data));
		if (result && target == Document::settings)
		{
			unsigned stash = 0, command = 0;
			for (auto& entry : settings.presets) entry.original = entry.stash ? stash++ : command++;
		}
		if (result && target == Document::notes)
			for (std::size_t i = 0; i < notes.size(); ++i) notes[i].original = i;
		if (result && target == Document::market)
			for (std::size_t i = 0; i < market.entries.size(); ++i) market.entries[i].original = i;
		return result;
	}
} // namespace retinue::poe2::companion
