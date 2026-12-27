module;
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

module retinue.poe2.companion.preferences;

namespace retinue::poe2::companion
{
	namespace
	{
		bool valid_line(std::string_view text, unsigned limit)
		{
			auto length = std::ranges::count_if(text, [](unsigned char c) { return (c & 0xc0) != 0x80; });
			return text.find_first_not_of(' ') != text.npos && length <= limit &&
			       std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
		}
	} // namespace

	session::Chord canonical(session::Chord key)
	{
		auto& k = key.symbol;
		if (k >= 'A' && k <= 'Z') k += 'a' - 'A';
		// Wayland reports keypad navigation symbols with Num Lock off. The
		// game shortcut always grabs the physical key in either state.
		constexpr unsigned keypad[]{
			0xffb7, 0xffb4, 0xffb8, 0xffb6, 0xffb2, 0xffb9, 0xffb3, 0xffb1, 0xffb5, 0xffb0, 0xffae};
		if (k >= 0xff95 && k <= 0xff9f) k = keypad[k - 0xff95];
		return key;
	}

	std::string key_name(session::Chord key)
	{
		std::string label;
		if (key.control) label += "Ctrl+";
		if (key.alt) label += "Alt+";
		if (key.shift) label += "Shift+";
		auto k = key.symbol;
		if (k >= 0xffbe && k <= 0xffc9) label += "F" + std::to_string(k - 0xffbd);
		else if (k >= 0xffaa && k <= 0xffb9) label += "Num " + std::string(1, char(k - 0xff80));
		else if (k == 32) label += "Space";
		else if (k >= 0xff51 && k <= 0xff54) label += std::array{"Left", "Up", "Right", "Down"}[k - 0xff51];
		else if (k >= 'a' && k <= 'z') label += char(k - 32);
		return label;
	}

	bool Replies::valid() const
	{
		if (groups[0].size() != quick_labels.size()) return false;
		for (auto& group : groups)
		{
			if (group.size() > 8) return false;
			for (auto& reply : group)
				if (!valid_line(reply, 256)) return false;
		}
		return true;
	}

	Settings::Settings()
	{
		for (auto& row : hazards)
			if (!row.group) warnings.try_emplace(row.id);
	}

	std::string Settings::key_problem(unsigned index, session::Chord key) const
	{
		auto k = key.symbol;
		if (k == 0xffc6) return "F9 opens Settings";
		bool allowed =
			(k >= 0xffbe && k <= 0xffc9) || (k >= 0xffaa && k <= 0xffb9 && (key.control || key.alt)) ||
			(k == 32 && (key.shift || key.alt || key.control)) || (k >= 0xff51 && k <= 0xff54 && key.alt) ||
			(k >= 'a' && k <= 'z' && (key.alt || (key.control && !std::string_view("acvxyz").contains(char(k)))));
		if (!allowed) return "Use a modified letter, arrow, keypad, Space or F key";
		for (unsigned i = 0; i < keys.size(); ++i)
			if (i != index && keys[i] == key) return key_name(key) + " is assigned to " + shortcut_titles[i];
		for (auto& preset : presets)
			if (preset.key && key == session::Chord{0xffbd + preset.key})
				return key_name(key) + " is assigned to " + preset.name;
		return {};
	}

	std::string Settings::preset_problem() const
	{
		unsigned stash = 0, commands = 0;
		std::set<unsigned> assigned;
		for (auto& p : presets)
		{
			if (p.stash) ++stash;
			else ++commands;
			if (stash > 10 || commands > 6) return "Limit: 10 stash searches and 6 commands";
			if (!valid_line(p.name, 48)) return "Use a name of 1 to 48 characters";
			if (!valid_line(p.value, 256)) return "Use a single line of 1 to 256 characters";
			if (!p.key) continue;
			if (!std::ranges::contains(function_keys, p.key) || !assigned.insert(p.key).second ||
				std::ranges::contains(keys, session::Chord{0xffbd + p.key}))
				return std::format("F{} unavailable or already assigned", p.key);
		}
		return {};
	}

	Rule const* Profiles::find(ProfileId key) const
	{
		auto it = std::ranges::find(rules, key, &Rule::key);
		return it == rules.end() ? nullptr : &*it;
	}

	unsigned Profiles::category(std::string_view name)
	{
		auto at = std::ranges::find(categories, name);
		return at == categories.end() ? 0 : unsigned(at - categories.begin());
	}

	std::vector<trade::Recipe> Profiles::recipes() const
	{
		std::vector<trade::Recipe> result;
		for (auto& rule : rules)
			if (rule.custom()) result.emplace_back(rule.key.id, rule.lower, rule.upper, rule.types);
		return result;
	}

	void Profiles::repair()
	{
		for (unsigned i = 0; i < defaults.size(); ++i)
		{
			if (auto* rule = find(defaults[i]); rule && rule->applies[i]) continue;
			for (auto& rule : rules)
				if (rule.applies[i])
				{
					defaults[i] = rule.key;
					break;
				}
		}
	}

	std::string Profiles::problem() const
	{
		if (!next_id || rules.size() > 12) return "Up to eight custom profiles";
		Profiles original;
		for (auto& builtin : original.rules)
			if (!find(builtin.key)) return "Missing built-in profile";
		std::set<std::string> names;
		for (auto& rule : rules)
		{
			if (!valid_line(rule.name, 32)) return "Use a name of 1 to 32 characters";
			auto name = rule.name.substr(rule.name.find_first_not_of(' '));
			name.erase(name.find_last_not_of(' ') + 1);
			for (auto& c : name)
				if (c >= 'A' && c <= 'Z') c += 32;
			if (!names.insert(name).second) return "Choose a different profile name";
			if (find(rule.key) != &rule) return "Duplicate profile";
			if (!rule.custom())
			{
				auto* preset = original.find(rule.key);
				if (!preset) return "Unknown built-in profile";
				auto expected = *preset;
				expected.applies = rule.applies;
				if (expected != rule) return "Invalid built-in profile";
				continue;
			}
			if (!rule.key.id || rule.key.id >= next_id) return "Invalid custom profile";
			if (rule.lower < -50 || rule.upper > 50 || rule.lower > rule.upper || rule.lower == 50 || rule.upper == -50)
				return "Invalid modifier range";
			for (auto& type : rule.types)
				if (!std::ranges::contains(sections, type) || std::ranges::count(rule.types, type) > 1)
					return "Unknown modifier type";
		}
		for (unsigned i = 0; i < defaults.size(); ++i)
			if (auto* rule = find(defaults[i]); !rule || !rule->applies[i])
				return "Choose a profile for " + std::string(category_names[i]);
		return {};
	}

	std::optional<bool> Settings::warning(trade::Modifier const& row) const
	{
		if (row.warning.empty()) return {};
		auto it = warnings.find(row.warning);
		if (it == warnings.end()) return false;
		auto& rule = it->second;
		if (!rule.minimum && !rule.maximum) return true;
		if (!row.warning_roll) return {};
		return (!rule.minimum || *row.warning_roll >= *rule.minimum) &&
		       (!rule.maximum || *row.warning_roll <= *rule.maximum);
	}

	bool waystone(trade::Item const& item)
	{
		return item.item_class == "Waystones" || item.category == "map.waystone";
	}

	std::vector<WarningLine> warning_lines(trade::Item const& item)
	{
		bool ready = item.ranking == "ready" && !std::ranges::contains(item.conditions, "Unidentified");
		std::vector<WarningLine> lines;
		for (unsigned i = 0; i < item.modifiers.size(); ++i)
		{
			auto& mod = item.modifiers[i];
			if (mod.section == "property" || mod.section == "pseudo") continue;
			bool editable = ready && !mod.warning.empty();
			bool joined = false;
			if (editable && mod.group && !lines.empty())
			{
				auto& first = item.modifiers[lines.back().index];
				joined = first.group == mod.group && first.warning == mod.warning && first.section == mod.section;
			}
			if (!joined) lines.push_back({i, {}, {}, editable});
			auto& line = lines.back();
			if (joined) line.label += '\n';
			std::string_view text = mod.text;
			// Keep semantic parentheses. Only the numeric range after a roll belongs in the editor.
			if (editable || item.ranking == "loading")
			{
				for (auto pos = text.find('('); pos != text.npos; pos = text.find('(', pos + 1))
				{
					auto end = text.find(')', pos + 1);
					if (end == text.npos) break;
					auto range = text.substr(pos + 1, end - pos - 1);
					if (!pos || text[pos - 1] < '0' || text[pos - 1] > '9' ||
						range.find_first_of("0123456789") == range.npos ||
						range.find_first_not_of("0123456789.+-") != range.npos)
						continue;
					if (!line.ranges.empty()) line.ranges += ", ";
					line.ranges += range;
					line.label += text.substr(0, pos);
					text.remove_prefix(end + 1);
					pos = 0;
				}
			}
			line.label += text;
		}
		return lines;
	}

	WarningSummary summarize(trade::Item const& item, Settings const& settings)
	{
		if (std::ranges::contains(item.conditions, "Unidentified")) return {"Unidentified: modifiers hidden", true};
		if (item.ranking == "loading") return {"Checking modifiers...", true};
		if (item.ranking == "stale") return {"Not checked: outdated modifier data", true};
		if (item.ranking == "unknown_base") return {"Not checked: unknown Waystone base", true};
		if (item.ranking != "ready") return {"Not checked: modifier data unavailable", true};
		std::set<std::string_view> found;
		bool partial = false, has_modifiers = false;
		for (auto& row : item.modifiers)
		{
			if (row.section == "property" || row.section == "pseudo") continue;
			has_modifiers = true;
			auto check = settings.warning(row);
			if (!check) partial = true;
			else if (*check) found.insert(row.warning);
		}
		if (!has_modifiers && item.rarity != "Normal") return {"Not checked: missing modifiers", true};
		std::string label;
		if (!found.empty()) label = std::format("{} warning{}", found.size(), found.size() == 1 ? "" : "s");
		else if (settings.warnings.empty()) label = "No warnings configured";
		else label = partial ? "No match among checked modifiers" : "No matching warnings";
		if (partial) label += "  /  Incomplete check";
		return {label, partial, unsigned(found.size())};
	}
} // namespace retinue::poe2::companion
