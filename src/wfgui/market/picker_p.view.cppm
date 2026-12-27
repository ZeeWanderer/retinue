module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:picker_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct MarketPicker : View
	{
		OrderMenuState choice;
		Rect anchor;
		Size area;
		auto body() const
		{
			auto w = app();
			auto& options = order_choices(choice.field);
			Size size{194, 12. + 30 * options.size()};
			auto box =
				PopoverPlacement{anchor, HorizontalAlignment::center, 4}.resolve({0, 0, area.width, area.height}, size);
			auto rows = std::views::iota(0u, unsigned(options.size()));
			return VStack()
			{
				ForEach(
					rows, [](unsigned i) { return i; },
					[w, c = choice](unsigned i)
					{
						return Button(std::string(order_choices(c.field)[i]), [w, i] { w->order_choice(i); })
						    .buttonStyle(Pill{182, i == c.highlighted});
					});
			}
			.frame({.width = size.width, .height = size.height})
				.background(canvas, {.cornerRadius = 9})
				.border(hover, {.cornerRadius = 9})
				.blocksPointerEvents()
				.padding({.top = box.y, .leading = box.x});
		}
	};
} // namespace retinue::wfgui::views
