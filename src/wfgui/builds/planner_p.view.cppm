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

module retinue.wfgui.app:planner_p;
import :model;
import :style_p;
import :build_picker_p;
import :build_groups_p;
import :build_editor_p;
import :build_equipment_p;
import :build_discover_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Planner : View
	{
		Size size;
		auto body() const
		{
			auto m = &app()->planner;
			auto tab = m->tab();
			auto width = size.width - 40;
			auto span = std::min(138., (size.width - 32) / 3);
			auto area = Size{size.width, std::max(1., size.height - 50)};
			return VStack({.spacing = 8})
			{
				HStack({.spacing = 6})
				{
					Picker(m->tab.project(), [m](PlannerTab page) { m->show(page); })
					{
						Text("Groups").tag(PlannerTab::groups);
						Text("Equipment").tag(PlannerTab::equipment);
						Text("Discover").tag(PlannerTab::discover);
					}
					.pickerStyle(Pill{span});
				}
				.padding({.top = 12}).allowsHitTesting(!m->draft());
				if (!m->draft() && m->picking_item())
				{
					BuildPicker{.tab = tab, .size = area};
				}
				else
				{
					ScrollView({.limit = area, .track = 6}, m->viewport())
					{
						VStack({.spacing = 10})
						{
							if (!m->error().empty())
							{
								label(m->error(), 14, red).multiline().width(width);
							}
							if (m->busy())
							{
								label(m->draft() ? "Saving..." : "Loading...", 14, muted);
							}
							if (m->draft())
							{
								BuildEditor{.width = width};
							}
							else if (tab == PlannerTab::groups)
							{
								BuildGroups{.width = width};
							}
							else
							{
								if (!m->saved().empty())
								{
									Button("Saved  /  Open group", [m] { m->show(PlannerTab::groups); })
										.buttonStyle(Pill{195, true});
								}
								if (tab == PlannerTab::equipment)
								{
									BuildEquipment{.width = width};
								}
								else
								{
									BuildDiscover{.width = width};
								}
							}
						}
						.width(width).padding(16);
					};
				}
			};
		}
	};
} // namespace retinue::wfgui::views
