module;
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

module retinue.wfgui.app:order_menu_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OrderMenu : View
	{
		SortChoice choice;
		Rect anchor;
		Size area;
		auto body() const
		{
			auto w = app();
			auto m = &w->collection(choice.page);
			auto options = orderings(choice.page, choice.category);
			auto selected = m->filter->ordering(choice.page).sort;
			auto size = Size{200, 12. + 30 * options.size()};
			auto rect =
				PopoverPlacement{anchor, HorizontalAlignment::center, 4}.resolve({0, 0, area.width, area.height}, size);
			return VStack({.spacing = 2})
			{
				ForEach(
					options, [](Ordering option) { return unsigned(option.sort); },
					[w, m, selected, owner = choice](Ordering option)
					{
						auto sort = option.sort;
						auto on_hover = [w, m, owner, sort](bool inside)
						{
							if (!inside || !w->menu()) return;
							auto active = std::get_if<SortChoice>(&w->menu()->subject);
							if (active && *active == owner) m->sortFocus.set(sort);
						};
						return Button(std::string(option.label), [w, owner, sort] { w->choose_sort(owner, sort); })
						    .buttonStyle(Pill{184, selected == sort, 28})
						    .onHover(on_hover)
						    .focused(m->sortFocus, sort);
					});
			}
			.frame({.width = size.width, .height = size.height})
				.background(canvas, {.cornerRadius = 9})
				.border(hover, {.cornerRadius = 9})
				.blocksPointerEvents()
				.padding({.top = rect.y, .leading = rect.x});
		}
	};
} // namespace retinue::wfgui::views
