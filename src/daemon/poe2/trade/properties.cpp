module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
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
	double maximum_quality(Item const& item)
	{
		for (auto& row : item.modifiers)
			if (row.section == "implicit" && row.sources.size() == 1 &&
				row.sources.front() == "local_maximum_quality_is_%" && row.value && *row.value >= 0)
				return *row.value;
		return 20;
	}

	namespace
	{
		using Number = std::optional<double>;

		Number read(std::string_view& text)
		{
			while (text.starts_with(' ')) text.remove_prefix(1);
			if (text.starts_with('+')) text.remove_prefix(1);
			double n{};
			auto result = std::from_chars(text.data(), text.data() + text.size(), n, std::chars_format::fixed);
			if (result.ec != std::errc{} || !(n >= 0 && n <= 1e9)) return {};
			text.remove_prefix(result.ptr - text.data());
			return n;
		}

		Number average_damage(std::string_view s)
		{
			double total{};
			while (!s.empty())
			{
				auto a = read(s);
				if (!a || !s.starts_with('-')) return {};
				s.remove_prefix(1);
				auto b = read(s);
				if (!b || *b < *a) return {};
				total += (*a + *b) / 2;
				if (s.empty()) return total;
				if (!s.starts_with(',')) return {};
				s.remove_prefix(1);
			}
			return {};
		}

		void attach_filter(Item& item, Property& prop, std::string_view key, double value, bool selected = false)
		{
			prop.modifier = item.modifiers.size();
			auto& row = item.modifiers.emplace_back();
			row.section = "property";
			row.id = "property.";
			row.id += key;
			row.text = prop.text;
			row.value = value;
			row.resolution = "resolved";
			row.selected = selected;
		}

		Property computed(std::string_view name, double value, unsigned tone)
		{
			Property line{std::format("{}: {}", name, value)};
			line.values.emplace_back(name.size() + 2, line.text.size(), tone);
			return line;
		}

		struct Damage
		{
			std::string_view source, key, label;
		};
		constexpr std::array damage_types{Damage{"Physical Damage", "pdps", "Physical DPS"},
			Damage{"Elemental Damage", "edps", "Elemental DPS"}, Damage{"Chaos Damage", "cdps", "Chaos DPS"}};

		std::string_view key_for(std::string_view label, Item const& item)
		{
			if (item.rarity == "Gem")
			{
				if (label == "Sockets") return "gem_sockets";
				if (label == "Gem Level" || label == "Level") return "gem_level";
			}
			if (label == "Stack Size" && !item.instrument.empty()) return "stock";
			for (auto& d : damage_types)
				if (d.source == label) return d.key;
			static const std::map<std::string_view, std::string_view> ids{{"Quality", "quality"},
				{"Evasion Rating", "ev"}, {"Ward", "ward"}, {"Runic Ward", "ward"}, {"Armour", "ar"},
				{"Energy Shield", "es"}, {"Block chance", "block"}, {"Block Chance", "block"},
				{"Attacks per Second", "aps"}, {"Spirit", "spirit"}, {"Critical Strike Chance", "crit"},
				{"Critical Hit Chance", "crit"}, {"Reload Time", "reload_time"}};
			auto it = ids.find(label);
			return it == ids.end() ? std::string_view{} : it->second;
		}

		Number measure(std::string_view key, std::string_view value)
		{
			if (std::ranges::contains(damage_types, key, &Damage::key)) return average_damage(value);
			if (key == "gem_sockets")
			{
				if (value.find_first_not_of(" GBRW-") != value.npos) return {};
				auto slots = std::ranges::count_if(value, [](char c) { return c != ' ' && c != '-'; });
				if (slots > 0 && slots <= 6) return slots;
				return {};
			}
			auto n = read(value);
			if (!n) return {};
			if (key == "stock" && value.starts_with('/')) return n;
			if (key == "gem_level" && value == " (Max)") return n;
			if (key == "reload_time" && (value == "s" || value == " seconds")) return n;
			if (value.empty() || (value == "%" && (key == "quality" || key == "crit" || key == "block"))) return n;
			return {};
		}

		// A missing quality line means zero. A malformed or repeated line is
		// unknown; do not project it or build a filter from the first occurrence.
		struct Measurements
		{
			std::map<std::string_view, Number> values;
			std::vector<std::string_view> keys;

			explicit Measurements(Item& item)
			{
				keys.reserve(item.properties.size());
				for (auto& prop : item.properties)
				{
					constexpr std::string_view suffix = " (augmented)";
					bool augmented = prop.values.empty() && prop.text.ends_with(suffix);
					if (augmented) prop.text.resize(prop.text.size() - suffix.size());
					std::string_view text = prop.text;
					auto sep = text.find(": ");
					auto key = sep == text.npos ? std::string_view{} : key_for(text.substr(0, sep), item);
					keys.push_back(key);
					if (sep == text.npos) continue;
					if (prop.values.empty() && sep + 2 < text.size())
						prop.values.emplace_back(sep + 2, text.size(), augmented ? 1u : 0u);
					if (key.empty()) continue;
					auto [it, fresh] = values.try_emplace(key);
					it->second = fresh ? measure(key, text.substr(sep + 2)) : Number{};
				}
			}
			Number get(std::string_view key, Number fallback = {}) const
			{
				auto it = values.find(key);
				return it == values.end() ? fallback : it->second;
			}
		};

		struct Projection
		{
			double quality, limit;
			bool enabled;
			double operator()(double n) const
			{
				return enabled ? std::floor(n * (100 + limit) / (100 + quality)) : n;
			}
		};

		std::vector<Property> rates(Item& item, Measurements const& data, Projection quality, bool evaluate)
		{
			auto speed = data.get("aps", evaluate ? Number{1} : Number{});
			if (!speed || *speed <= 0) return {};
			double total{};
			std::vector<std::pair<Damage, double>> parts;
			for (auto& d : damage_types)
			{
				if (!data.values.contains(d.key)) continue;
				auto hit = data.get(d.key);
				if (!hit) return {};
				auto amount = d.key == "pdps" ? quality(*hit) : *hit;
				auto value = std::round(amount * *speed * 100) / 100;
				total += value;
				if (total > 1e9) return {};
				parts.emplace_back(d, value);
			}
			if (parts.empty()) return {};
			std::vector<Property> lines;
			auto add = [&](std::string_view key, std::string_view label, double value)
			{
				auto& prop = lines.emplace_back(computed(label, value, evaluate ? 1 : 0));
				if (key != "cdps") attach_filter(item, prop, key, value);
			};
			add("dps", "DPS", std::round(100 * total) / 100);
			for (auto& [d, value] : parts) add(d.key, d.label, value);
			return lines;
		}

		void requirements(Item& item)
		{
			std::set<std::string_view> seen;
			for (auto& prop : item.requirements)
			{
				if (!prop.values.empty()) continue;
				std::string_view text = prop.text;
				bool level = text.starts_with("Level: ");
				if (level) text.remove_prefix(7);
				auto start = prop.text.size() - text.size();
				auto n = read(text);
				if (!n || *n < 1 || *n > 10000 || *n != std::floor(*n)) continue;
				auto key = level && text.empty() ? "lvl" :
				           text == " Str"        ? "str" :
				           text == " Dex"        ? "dex" :
				           text == " Int"        ? "int" :
				                                   "";
				if (!*key || !seen.emplace(key).second) continue;
				prop.values.emplace_back(start, prop.text.size() - text.size(), 0u);
				attach_filter(item, prop, key, *n, level && item.rarity == "Unique");
			}
		}
	} // namespace

	void properties(Item& item, ItemPurpose purpose)
	{
		if (item.rarity == "Unique" && !std::ranges::contains(item.conditions, "Cultivated Vaal Unique"))
		{
			bool cultivated = std::ranges::contains(item.modifiers, "mutated", &Modifier::section);
			item.conditions.emplace_back(cultivated ? "Cultivated Vaal Unique" : "Not Cultivated Vaal Unique");
		}
		bool modifiable = !locked(item);
		if ((item.rarity == "Normal" || item.rarity == "Magic" || item.rarity == "Rare" || item.rarity == "Unique" ||
				item.rarity == "Gem") &&
			modifiable)
			item.conditions.emplace_back("Modifiable");

		// The model consumes the actual item. Only the buyer's search compares
		// upgradeable gear at its quality ceiling, never Inspect or seller rows.
		bool evaluate = purpose == ItemPurpose::evaluate;
		Measurements data(item);
		auto q = data.get("quality", 0);
		auto limit = maximum_quality(item);
		Projection project{q.value_or(0), limit, evaluate && modifiable && q && *q < limit};
		auto damage = rates(item, data, project, evaluate);
		std::optional<unsigned> first_hit;
		for (unsigned i = 0; i < item.properties.size(); ++i)
		{
			auto key = data.keys[i];
			if (key.empty()) continue;
			if (std::ranges::contains(damage_types, key, &Damage::key))
			{
				if (!first_hit) first_hit = i;
				continue;
			}
			auto& prop = item.properties[i];
			auto n = data.get(key);
			if (!n) continue;
			if (key == "gem_sockets") prop = computed("Sockets", *n, 0);
			if (project.enabled && (key == "ar" || key == "ev" || key == "es" || key == "ward"))
			{
				*n = project(*n);
				prop = computed(std::string_view(prop.text).substr(0, prop.text.find(':')), *n, 1);
			}
			bool selected = key == "stock" || key == "gem_level" || key == "gem_sockets" ||
			                (key == "quality" && (item.rarity == "Gem" || *n > limit));
			attach_filter(item, prop, key, *n, selected);
		}
		if (first_hit && !damage.empty() && purpose != ItemPurpose::estimate)
		{
			auto& rows = item.properties;
			unsigned insert_at = 0;
			if (purpose != ItemPurpose::inspect)
			{
				insert_at = *first_hit;
				auto next = insert_at;
				for (unsigned i = insert_at + 1; i < rows.size(); ++i)
					if (!std::ranges::contains(damage_types, data.keys[i], &Damage::key))
						rows[next++] = std::move(rows[i]);
				rows.resize(next);
			}
			rows.insert(rows.begin() + insert_at, std::make_move_iterator(damage.begin()),
				std::make_move_iterator(damage.end()));
		}
		requirements(item);
	}
} // namespace retinue::service::trade
