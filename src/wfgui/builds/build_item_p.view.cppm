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

module retinue.wfgui.app:build_item_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildItemCard : View
	{
		PlannerTab tab;
		BuildItem item;
		ui::ImageResource picture;
		double width;
		auto body() const
		{
			auto m = &app()->planner;
			return Button([m, tab = tab, item = item] { m->browse(tab, item); })
			{
				HStack({.spacing = 8})
				{
					thumbnail(picture, 54);
					VStack({.spacing = 3})
					{
						label(item.name, 15).width(width - 80);
						label(item.owned ? std::format("{} owned", item.owned) : item.category, 13,
							item.owned ? green : muted)
							.width(width - 80);
					};
				}
				.frame({.width = width, .height = 68});
			}
			.buttonStyle(Tint{tile}).help(item.name);
		}
	};
} // namespace retinue::wfgui::views
