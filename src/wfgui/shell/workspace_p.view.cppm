module;
#include <cstdint>
#include <tuple>
#include <utility>

module retinue.wfgui.app:workspace_p;
import :model;
import :style_p;
import :sidebar_p;
import :page_p;
import :account_p;
import :settings_p;
import :planner_p;
import :rail_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Workspace : View
	{
		static constexpr double railWidth = 400;
		Size size;
		Page page;
		double left, right;
		bool docked;
		bool operator==(Workspace const&) const = default;

		// Column counts and toolbar breaks depend on the current available width.
		auto animatableData()
		{
			return std::tie(left, right);
		}

		auto body() const
		{
			constexpr double gap = 7;
			auto sidebar = Sidebar::compact + left * (Sidebar::expanded - Sidebar::compact);
			auto rail = app()->navigation->supports_dock() ? (railWidth + gap) * right : 0.;
			auto center = Size{size.width - sidebar - gap - rail, size.height};
			return HStack()
			{
				Sidebar{.size = {sidebar, size.height}}.focusSection().inspectionID<"left-rail">().padding(
					{.trailing = gap});
				ZStack(Alignment::topLeading)
				{
					if (page <= Page::relics)
					{
						CollectionPage{.page = page, .size = center}.id(unsigned(page));
					}
					else if (page == Page::market)
					{
						Account{.size = center};
					}
					else if (page == Page::settings)
					{
						Settings{.size = center};
					}
					else
					{
						// The picker and Discover list each mount one search field.
						Planner{.size = center}.environment<PlannerSearch>(app()->build_search());
					}
				}
				.frame({.width = center.width, .height = center.height, .alignment = Alignment::topLeading})
					.clipped()
					.background(panel, {.cornerRadius = 10})
					.focusSection({.isDefault = true})
					.inspectionID<"center-rail">();
				if (rail > 0)
				{
					RightRail{.size = {railWidth, size.height}}
						.focusSection()
						.clipped()
						.inspectionID<"right-rail">()
						.padding({.leading = gap})
						.frame({.width = rail, .height = size.height, .alignment = Alignment::leading})
						.clipped()
						.allowsHitTesting(docked);
				}
			}
			.frame({.width = size.width, .height = size.height, .alignment = Alignment::leading});
		}
	};
} // namespace retinue::wfgui::views
