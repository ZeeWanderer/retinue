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

module retinue.wfgui.app:build_plan_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline std::string resources(service::FormaPlan const& result)
	{
		unsigned regular{}, omni{}, umbral{}, swaps{};
		for (auto& op : result.operations)
		{
			if (!op.swap_with.empty()) ++swaps;
			else if (op.polarity == "omni") ++omni;
			else if (op.polarity == "umbral") ++umbral;
			else ++regular;
		}
		std::string text;
		auto add = [&](unsigned count, std::string_view name)
		{
			if (!count) return;
			if (!text.empty()) text += "   /   ";
			text += std::format("{} {}", count, name);
		};
		if (!regular && !omni && !umbral) text = "0 Forma";
		add(regular, "Forma");
		add(omni, "Omni Forma");
		add(umbral, "Umbral Forma");
		add(swaps, swaps == 1 ? "swap" : "swaps");
		return text;
	}

	struct BuildPlan : View
	{
		double width;
		auto body() const
		{
			auto m = &app()->planner;
			auto result = m->plan();
			auto fit = m->fit();
			using Basis = service::FormaPlan::Basis;
			using enum service::FormaPlan::Status;
			std::string status = result->status == optimal    ? "Optimal" :
			                     result->status == feasible   ? "Feasible" :
			                     result->status == impossible ? "Impossible" :
			                     result->status == limit      ? "Search limit" :
			                                                    "Incomplete";
			auto ready = result->status == optimal || result->status == feasible;
			auto reason = result->detail;
			if (reason.empty() && result->status == impossible) reason = "No shared layout fits these options.";
			if (reason.empty() && result->status == limit) reason = "Search stopped before finding a layout.";
			if (reason.empty() && result->status == incomplete) reason = "Missing build or equipment data.";
			std::string final;
			for (auto& slot : result->slots)
			{
				if (!final.empty()) final += "   /   ";
				final += slot.id + ": " + slot.after;
			}
			return VStack({.spacing = 7})
			{
				label(ready ? std::format("{}   /   Cost {}", status, result->cost) : status, 16, ready ? green : gold);
				if (result->basis != Basis::authored)
				{
					label(result->basis == Basis::owned ? "Verified owned copy" : "Saved baseline only", 14, muted);
				}
				if (!reason.empty())
				{
					label(reason, 14, muted).multiline().width(width);
				}
				if (ready)
				{
					label(resources(*result), 14, gold).multiline().width(width);
					if (result->operations.empty() && fit)
					{
						label("No polarity changes needed", 14, green);
					}
					label("Final polarities: " + final, 14, muted).multiline().width(width);
					if (fit)
					{
						label(std::format("Planned capacity: {} / {}", fit->used, fit->capacity), 14, green);
					}
					else
					{
						label("No valid fit for the selected build", 14, gold).multiline().width(width);
					}
				}
				ForEach(
					std::views::iota(0u, unsigned(result->operations.size())), [](auto i) { return i; },
					[result, width = width](unsigned i)
					{
						auto& op = result->operations[i];
						return label(
							op.slot + "   " + (op.swap_with.empty() ? op.polarity : "Swap with " + op.swap_with), 14,
							gold)
						    .multiline()
						    .width(width);
					});
				ForEach(
					std::views::iota(0u, unsigned(result->warnings.size())), [](auto i) { return i; },
					[result, width = width](unsigned i)
					{ return label(result->warnings[i], 14, gold).multiline().width(width); });
			};
		}
	};
} // namespace retinue::wfgui::views
