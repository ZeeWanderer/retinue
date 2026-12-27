module;
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.daemon.poe2.trade.service;
import retinue.operations;

namespace retinue::service::trade
{
	namespace
	{
		std::string_view local(std::string_view s)
		{
			if (s.ends_with(" (Local)")) s.remove_suffix(8);
			return s;
		}
		bool digit(char c)
		{
			return c >= '0' && c <= '9';
		}
		bool numeric(std::string_view s)
		{
			if (s.starts_with('+') || s.starts_with('-')) s.remove_prefix(1);
			return !s.empty() && digit(s.front());
		}
		std::optional<double> take(std::string_view& s)
		{
			if (!numeric(s)) return {};
			auto first = s.data() + s.starts_with('+');
			auto end = first + (*first == '-');
			auto stop = s.data() + s.size();
			while (end != stop && digit(*end)) ++end;
			if (stop - end > 1 && *end == '.' && digit(end[1]))
			{
				++end;
				while (end != stop && digit(*end)) ++end;
			}
			double n{};
			auto result = std::from_chars(first, end, n, std::chars_format::fixed);
			if (result.ec != std::errc{} || result.ptr != end) return {};
			s.remove_prefix(end - s.data());
			return n;
		}
		std::optional<Roll> read_roll(std::string_view& s)
		{
			auto value = take(s);
			if (!value) return {};
			Roll out{*value, *value, *value};
			auto rest = s;
			if (rest.starts_with(' ')) rest.remove_prefix(1);
			if (!rest.starts_with('(') || !numeric(rest.substr(1))) return out;
			rest.remove_prefix(1);
			auto low = take(rest);
			if (!low) return {};
			auto high = low;
			if (rest.starts_with('-'))
			{
				rest.remove_prefix(1);
				high = take(rest);
			}
			if (!high || !rest.starts_with(')')) return {};
			s = rest.substr(1);
			out.min = std::min(*low, *high);
			out.max = std::max(*low, *high);
			return out;
		}
		bool match(std::string_view format, std::string_view text, bool negate, Modifier& row)
		{
			bool trusted = true;
			double sum{};
			std::string shown;
			bool ordered = format.contains("# to #");
			while (!format.empty())
			{
				auto pos = format.find('#');
				auto fixed = format.substr(0, pos);
				if (pos != format.npos && fixed.ends_with('+')) fixed.remove_suffix(1);
				if (!text.starts_with(fixed)) return false;
				shown += fixed;
				text.remove_prefix(fixed.size());
				if (pos == format.npos) break;
				format.remove_prefix(pos + 1);
				auto number = text;
				auto roll = read_roll(text);
				if (!roll) return false;
				auto end = number;
				take(end);
				shown += number.substr(0, number.size() - end.size());
				if (negate) *roll = {-roll->value, -roll->max, -roll->min};
				if (std::abs(roll->value) > 1e9) row.resolution = "unsupported_filter";
				if (roll->value < roll->min || roll->value > roll->max || std::abs(roll->min) > 1e9 ||
					std::abs(roll->max) > 1e9)
					trusted = false;
				sum += roll->value;
				row.rolls.push_back(*roll);
			}
			if (!text.empty()) return false;
			if (ordered && row.rolls.size() == 2 && row.rolls[0].value > row.rolls[1].value)
				row.resolution = "unsupported_filter";
			if (!row.rolls.empty()) row.value = sum / row.rolls.size();
			if (!trusted) row.rolls.clear();
			if (!negate && !row.text.contains('\n')) row.text = std::move(shown);
			return true;
		}
	} // namespace

	// The signature only narrows candidates. Literal numbers, option stats,
	// range order and the exact capture positions still need verification.
	std::string shape(std::string_view input)
	{
		std::string out;
		auto s = local(input);
		while (!s.empty())
		{
			if (s.starts_with("+#")) s.remove_prefix(1);
			if (s.front() == '#')
			{
				out += '#';
				s.remove_prefix(1);
			}
			else if (numeric(s))
			{
				if (!read_roll(s)) return {};
				out += '#';
			}
			else
			{
				out += s.front();
				s.remove_prefix(1);
			}
		}
		return out;
	}

	std::optional<std::string> prediction_line(std::string_view s)
	{
		std::string text;
		while (!s.empty())
		{
			if (!numeric(s))
			{
				text += s.front();
				s.remove_prefix(1);
				continue;
			}
			auto number = s;
			auto roll = read_roll(s);
			if (!roll || std::abs(roll->value) > 1e9) return {};
			auto end = number;
			take(end);
			text += number.substr(0, number.size() - end.size());
		}
		return text;
	}

	std::optional<double> warning_roll(std::string_view s)
	{
		std::optional<double> result;
		while (!s.empty())
		{
			if (!numeric(s))
			{
				s.remove_prefix(1);
				continue;
			}
			auto roll = read_roll(s);
			if (!roll || result || std::abs(roll->value) > 1e9) return {};
			result = roll->value;
		}
		return result;
	}

	bool resolve(Modifier& row, Index const& stats)
	{
		auto text = clean(row.text);
		row.resolution = "unknown";
		for (bool negate : {false, true})
		{
			if (negate)
			{
				if (!text.contains(" reduced ")) break;
				for (auto at = text.find(" reduced "); at != text.npos; at = text.find(" reduced ", at))
					text.replace(at, 9, " increased ");
			}
			auto lookup = stats.matches.find(row.section + ":" + shape(text));
			if (lookup == stats.matches.end()) continue;
			std::set<std::string> ids;
			std::string_view pattern;
			Modifier result;
			for (auto index : lookup->second)
			{
				auto& candidate = stats.entries[index];
				auto literal = local(candidate.label);
				Modifier matched = row;
				matched.resolution = candidate.options.empty() ? "resolved" : "unsupported_filter";
				if (!match(literal, text, negate, matched)) continue;
				if (!ids.empty() && (pattern != literal || matched.resolution != result.resolution))
				{
					row.resolution = "ambiguous";
					return true;
				}
				pattern = literal;
				result = std::move(matched);
				ids.emplace(candidate.id);
			}
			if (ids.empty()) continue;
			for (auto& id : ids)
			{
				if (!result.id.empty()) result.id += ',';
				result.id += id;
			}
			if (result.id.size() > 512)
			{
				row.resolution = "ambiguous";
				return true;
			}
			row = std::move(result);
			return true;
		}
		return false;
	}
} // namespace retinue::service::trade
