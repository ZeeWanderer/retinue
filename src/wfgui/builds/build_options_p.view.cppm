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

module retinue.wfgui.app:build_options_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OptionStyle
	{
		auto body(Text label, bool selected, ButtonState state) const
		{
			return Pill{146, selected}.body(std::move(label), state);
		}
	};

	struct BuildSettings : View
	{
		[[retinue::Environment]] App workspace;
		double width;
		auto body() const
		{
			auto m = &workspace->planner;
			auto $options = m->options.binding();
			VStack({.spacing = 10})
			{
				label("Forma options", 18);
				HFlow({.spacing = 6, .lineSpacing = 6})
				{
					Toggle("Preserve slots", $options.preserve);
					Toggle("Allow Umbral", $options.umbral);
					Toggle("Allow Omni", $options.omni);
					if ($options.omni())
					{
						Toggle("Prefer Omni", $options.prefer);
					}
				}
				.width(width).toggleStyle(OptionStyle{});
				HStack({.spacing = 8})
				{
					label("Forma limit", 14, muted);
					field($options.budget, 80);
					if ($options.budget().empty())
					{
						label("Unlimited", 14, muted);
					}
				};
				if (m->superseded())
				{
					label("This group changed. Cancel to review the latest version.", 14, red).multiline().width(width);
				}
				HStack({.spacing = 8})
				{
					Button("Cancel", [m] { m->back(); });
					if (!m->superseded())
					{
						Button("Apply", [m] { m->save_options(); }).buttonStyle(Pill{96, true});
					}
				}
				.buttonStyle(Pill{96});
			}
			.disabled(m->busy());
		}
	};
} // namespace retinue::wfgui::views
