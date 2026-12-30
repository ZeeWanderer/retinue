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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:search_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct SearchCapsule : View
	{
		TextInput editor;
		Binding<std::string> query;
		FocusState<> editing;
		std::string prompt;
		double width;
		bool fill{};

		auto body() const
		{
			auto field = editor.bound(query);
			bool empty = field.text().empty();
			bool expanded = editing() || !empty;
			auto available = expanded ? std::max(0., width - 64) : 0.;
			auto minimum = fill ? available : std::min(144., available);
			auto focus = editing;
			HStack()
			{
				tool("ui/search", prompt + " (Ctrl+F)", [focus] { focus.set(true); }, 32, Tint{.radius = 16});
				TextField(field, {.size = 14})
					.prompt(label(prompt, 14, muted))
					.focused(editing)
					.textFieldStyle({.selection = {0xff694ba5}, .fit = ContentWidth{minimum, available, 11}})
					.height(32);
				ZStack()
				{
					if (!empty)
					{
						tool(
							"ui/window-close", "Clear search",
							[edit = field, focus]
							{
								(void)edit.set("");
								focus.set(true);
							},
							28, Tint{.radius = 14});
					}
				}
				.frame({.width = expanded ? 32. : 0., .height = 32}).clipped();
			}
			.background(tile, {.cornerRadius = 16})
				.border(ink, {.width = editing() ? 1. : 0., .cornerRadius = 16})
				.clipped()
				.inspectionID<"page.search">()
				.frame({.width = width, .alignment = Alignment::trailing})
				.animation({std::chrono::milliseconds(200), Curve::ease_in_out}, expanded);
		}
	};
} // namespace retinue::wfgui::views
