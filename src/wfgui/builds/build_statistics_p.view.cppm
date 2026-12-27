module;
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:build_statistics_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline std::string stat_label(std::string name)
	{
		if (name == "theoretical_burst_dps") return "Burst DPS";
		if (name == "theoretical_sustained_dps") return "Sustained DPS";
		if (auto slash = name.find('/'); slash != name.npos) name.erase(0, slash + 1);
		for (auto& c : name)
			if (c == '_' || c == '-' || c == '.') c = ' ';
		if (!name.empty()) name.front() = char(std::toupper(static_cast<unsigned char>(name.front())));
		return name;
	}

	inline std::string reading(service::BuildStats::Metric const& metric)
	{
		auto& name = metric.name;
		if (name.ends_with("_chance") || name.starts_with("ability_") || name == "armor_reduction")
			return std::format("{:.4g}%", metric.value * 100);
		if (name.ends_with("_multiplier")) return std::format("{:.4g}x", metric.value);
		if (name.ends_with("_seconds") || name.ends_with(".seconds") || name == "reload_time")
			return std::format("{:.4g} s", metric.value);
		return std::format("{:.5g}", metric.value);
	}

	inline auto effect_row(BuildAnalysis const& data, unsigned i, double width)
	{
		auto& rule = data.result.conditions[i];
		auto count = data.counts[i];
		auto active = count() == "1";
		return HStack({.spacing = 8})
		{
			label(stat_label(rule.key), 14)
				.frame({.width = width - 161, .alignment = Alignment::leading})
				.help(rule.key);
			if (!rule.enabled)
			{
				label("Not applicable", 14, muted).width(153);
			}
			else if (rule.automatic)
			{
				label(active ? "On (automatic)" : "Off (automatic)", 14, muted).width(153);
			}
			else if (rule.limit == 1)
			{
				Button(active ? "On" : "Off", [count, active] { count.set(active ? "0" : "1"); })
					.buttonStyle(Pill{153, active});
			}
			else
			{
				field(count.binding(), 66);
				Button(std::format("Max {}", rule.limit),
					[count, limit = rule.limit] { count.set(std::to_string(limit)); })
					.buttonStyle(Pill{79});
			}
		};
	}

	inline auto outcomes(service::BuildStats::State const& state, std::string title, double width)
	{
		return VStack({.spacing = 4})
		{
			label(title + " per projectile", 14, muted).frame({.width = width, .alignment = Alignment::leading});
			ForEach(
				state.outcomes, [](auto& hit) { return hit.tier; },
				[width](auto& hit)
				{
					auto kind = hit.tier ? std::format("Tier {} crit", hit.tier) : std::string("Non-crit");
					return HStack()
					{
						label(std::format("{} ({:.4g}%)", kind, 100 * hit.probability), 14)
							.frame({.width = width * .43, .alignment = Alignment::leading});
						label(std::format("{:.5g} raw", hit.raw), 14)
							.frame({.width = width * .27, .alignment = Alignment::trailing});
						label(std::format("{} health", hit.health), 14)
							.frame({.width = width * .30, .alignment = Alignment::trailing});
					};
				});
		};
	}

	inline auto stats_table(BuildAnalysis const& data, unsigned index, double width)
	{
		using State = service::BuildStats::State;
		using Metric = service::BuildStats::Metric;
		static constexpr std::array names{"Selected", "Inactive", "Lower", "Upper"};
		auto& states = data.result.states;
		auto& chosen = states.front();
		State const* other = states.size() > index && index ? &states[index] : nullptr;
		double number = std::min(128., width * .24);
		double name = width - number * (other ? 2 : 1);
		auto title = other ? names[unsigned(other->mode)] : "";
		return VStack({.spacing = 6})
		{
			HStack()
			{
				label("Metric", 14, muted).frame({.width = name, .alignment = Alignment::leading});
				label("Selected", 14, gold).frame({.width = number, .alignment = Alignment::trailing});
				if (other)
				{
					label(title, 14, muted).frame({.width = number, .alignment = Alignment::trailing});
				}
			};
			ForEach(
				std::views::iota(0u, unsigned(chosen.metrics.size())), [](auto i) { return i; },
				[&chosen, other, name, number](unsigned i)
				{
					auto& metric = chosen.metrics[i];
					std::string compared = "-";
					if (other)
					{
						auto it = std::ranges::find(other->metrics, metric.name, &Metric::name);
						if (it != other->metrics.end()) compared = reading(*it);
					}
					return HStack()
					{
						label(stat_label(metric.name), 14)
							.multiline()
							.frame({.width = name, .alignment = Alignment::leading})
							.help(metric.name);
						label(reading(metric), 14, gold).frame({.width = number, .alignment = Alignment::trailing});
						if (other)
						{
							label(compared, 14, muted).frame({.width = number, .alignment = Alignment::trailing});
						}
					};
				});
			if (!chosen.outcomes.empty())
			{
				outcomes(chosen, "Selected", width);
			}
			if (other && !other->outcomes.empty())
			{
				outcomes(*other, title, width);
			}
		};
	}

	struct BuildStatistics : View
	{
		double width;
		bool weapon;

		auto body() const
		{
			auto m = &app()->planner;
			auto data = m->analysis();
			bool changed = data && data->changed(m->armor());
			auto busy = m->busy();
			auto scenario = m->scenario();
			return VStack({.spacing = 10})
			{
				if (data && !data->result.profile.empty())
				{
					label(data->result.profile, 15, ink).multiline().width(width);
				}
				if (data)
				{
					ForEach(
						std::views::iota(0u, unsigned(data->counts.size())), [](auto i) { return i; },
						[data, width = width](unsigned i) { return effect_row(*data, i, width); });
				}
				if (!data || !data->result.states.empty())
				{
					HStack({.spacing = 8})
					{
						if (weapon)
						{
							label("Target armor", 14, muted);
							field(m->armor.binding(), 94);
						}
						Button(busy ? "Calculating..." :
							   data ? "Recalculate" :
									  "Calculate",
							[m] { m->statistics(); })
							.buttonStyle(Pill{132, changed || !data});
					};
				}
				if (data && !data->result.states.empty())
				{
					if (changed)
					{
						label("Inputs changed. Results below use the previous values.", 14, gold)
							.multiline()
							.width(width);
					}
					if (data->result.states.size() == 4)
					{
						HStack({.spacing = 6})
						{
							label("Compare", 14, muted);
							Picker(m->scenario.binding())
							{
								Text("Inactive").tag(1u);
								Text("Lower").tag(2u);
								Text("Upper").tag(3u);
							}
							.pickerStyle(Pill{94});
						};
					}
					stats_table(*data, scenario, width);
				}
				if (data)
				{
					if (!data->result.excluded.empty())
					{
						label(data->result.states.empty() ? "Stats unavailable" : "Limits and assumptions", 15, gold)
							.frame({.width = width, .alignment = Alignment::leading});
						ForEach(
							std::views::iota(0u, unsigned(data->result.excluded.size())), [](auto i) { return i; },
							[data, width = width](unsigned i)
							{
								return label(data->result.excluded[i], 14, muted)
								    .multiline()
								    .frame({.width = width, .alignment = Alignment::leading});
							});
					}
					label(data->result.rules, 13, muted).multiline().width(width).help(data->result.source_digest);
				}
			}
			.allowsHitTesting(!busy);
		}
	};
} // namespace retinue::wfgui::views
