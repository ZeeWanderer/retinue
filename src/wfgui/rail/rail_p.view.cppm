module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <chrono>
#include <functional>
#include <vector>

module retinue.wfgui.app:rail_p;
import :model;
import :style_p;
import :market_search_p;
import :activity_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct RightRail : View
	{
		Size size;
		bool operator==(RightRail const&) const = default;
		auto tab(Rail rail, std::string text, std::string image) const
		{
			auto w = app();
			bool current = w->navigation->rail() == rail;
			auto width = size.width / 2;
			auto tint = current ? ink : muted;
			return Button([w, rail] { w->navigate([=](Navigation& n) { n.show(rail); }); })
			{
				HStack({.spacing = 5})
				{
					Rectangle{}.fill(tint).frame({.width = 19, .height = 19}).mask()
					{
						icon(image, 19);
					};
					label(text, 16, tint);
				}
				.frame({.width = width, .height = 36}).overlay(Alignment::bottom)
				{
					if (current)
					{
						Rectangle{}.fill(ink).frame({.width = width - 14, .height = 2});
					}
				};
			}
			.buttonStyle(Tint{.radius = 7});
		}
		auto body() const
		{
			auto w = app();
			bool events = w->navigation->rail() == Rail::activity;
			return VStack({.spacing = 8})
			{
				HStack()
				{
					tab(Rail::activity, "Timers & Events", "ui/world");
					tab(Rail::market, "WFMarket", "ui/market");
				};
				if (events)
				{
					Activity{.size = {size.width - 10, size.height - 44}};
				}
				else
				{
					MarketSearch{.size = {size.width - 20, size.height - 44}};
				}
			}
			.frame({.width = size.width, .height = size.height, .alignment = Alignment::top})
				.clipped()
				.background(panel, {.cornerRadius = 10})
				.blocksPointerEvents();
		}
	};
} // namespace retinue::wfgui::views
