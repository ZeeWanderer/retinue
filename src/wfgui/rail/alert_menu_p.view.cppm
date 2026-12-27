module;
#include <algorithm>
#include <array>
#include <chrono>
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

module retinue.wfgui.app:alert_menu_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct AlertOptionStyle
	{
		ReadOnly<unsigned> highlight;
		unsigned index;
		auto body(auto content, ButtonState state) const
		{
			return Tint{highlight() == index ? accent : panel, 4}.body(std::move(content), state);
		}
	};

	struct AlertMenu : View
	{
		AlertChoice choice;
		Rect anchor;
		Size area;
		auto body() const
		{
			auto w = app();
			auto box = choice.placement(anchor, area);
			auto rows = std::views::iota(0u, unsigned(choice.options.size()));
			auto option = [w, picker = choice, width = box.width - 14](unsigned i)
			{
				bool lifetime = picker.field == AlertField::lifetime;
				auto title = alert_label(picker.field, picker.options[i]);
				if (lifetime)
				{
					if (i == 1) title += " (while open)";
					if (i == 2) title += " (persistent)";
				}
				return Button([w, i] { w->choose_alert(i); })
				{
					HStack({.spacing = 5})
					{
						ZStack()
						{
							if (picker.selected == i)
							{
								icon("market/wfgui-check", 14);
							}
						}
						.frame({.width = 16, .height = 18});
						label(title, 14).frame({.width = width - 28, .alignment = Alignment::leading});
					}
					.frame({.width = width, .height = AlertChoice::line});
				}
				.buttonStyle(AlertOptionStyle{picker.highlight.project(), i})
					.focused(w->alertFocus, i)
					.scrollTarget(AlertChoice::target(i));
			};
			return ScrollView({.limit = {box.width - 8, box.height - 8}, .track = 4}, w->alert_scroll)
			{
				VStack()
				{
					ForEach(rows, [](unsigned i) { return i; }, option);
				};
			}
			.padding(4)
				.background(panel, {.cornerRadius = 8})
				.border(hover, {.cornerRadius = 8})
				.blocksPointerEvents()
				.padding({.top = box.y, .leading = box.x});
		}
	};
} // namespace retinue::wfgui::views
