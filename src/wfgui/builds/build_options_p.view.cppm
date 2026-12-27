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
		double width;
		auto body() const
		{
			auto m = &app()->planner;
			auto options = m->options.binding();
			return VStack({.spacing = 10})
			{
				label("Forma options", 18);
				HFlow({.spacing = 6, .lineSpacing = 6})
				{
					Toggle("Preserve slots", options.binding<&BuildOptions::preserve>()).toggleStyle(OptionStyle{});
					Toggle("Allow Umbral", options.binding<&BuildOptions::umbral>()).toggleStyle(OptionStyle{});
					Toggle("Allow Omni", options.binding<&BuildOptions::omni>()).toggleStyle(OptionStyle{});
					if (options.project<&BuildOptions::omni>()())
					{
						Toggle("Prefer Omni", options.binding<&BuildOptions::prefer>()).toggleStyle(OptionStyle{});
					}
				}
				.width(width);
				HStack({.spacing = 8})
				{
					label("Forma limit", 14, muted);
					field(options.binding<&BuildOptions::budget>(), 80);
					if (options.project<&BuildOptions::budget>()->empty())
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
					Button("Cancel", [m] { m->back(); }).buttonStyle(Pill{96});
					if (!m->superseded())
					{
						Button("Apply", [m] { m->save_options(); }).buttonStyle(Pill{96, true});
					}
				};
			}
			.disabled(m->busy());
		}
	};
} // namespace retinue::wfgui::views
