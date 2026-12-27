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

module retinue.wfgui.app:category_tabs_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct TabStyle
	{
		Page page;
		bool operator==(TabStyle const&) const = default;
		double tab() const
		{
			return page == Page::foundry ? 36 : page == Page::relics ? 40 : 38;
		}
		double gap() const
		{
			return page == Page::foundry ? 4 : 5;
		}
		double height() const
		{
			return page == Page::mastery || page == Page::inventory ? 34 : 32;
		}
		double caption() const
		{
			return 100;
		}
	};

	struct CategoryTabs : View
	{
		TabStyle layout;
		bool operator==(CategoryTabs const&) const = default;
		auto body() const
		{
			auto w = app();
			auto page = layout.page;
			auto m = &w->collection(page);
			auto selected = m->filter->category;
			auto all = categories(page);
			auto tab = [w, m, page, all, selected, s = layout](unsigned i)
			{
				auto cat = all[i];
				bool current = selected == i;
				auto symbol = page == Page::foundry ? 22. : page == Page::relics ? 24. : 20.;
				return Button(
					[w, m, page, i]
					{
						if (page == Page::relics) w->select_family(Family(i));
						else if (m->filter->category != i) m->edit([i](Filter& f) { f.category = i; });
					})
				{
					HStack()
					{
						ZStack()
						{
							if (cat.icon == "V")
							{
								label("V", 16);
							}
							else
							{
								icon(cat.icon, symbol);
							}
						}
						.frame({.width = s.tab(), .height = s.height()});
						label(std::string(cat.name), page == Page::foundry ? 14 : 13)
							.padding({.trailing = 8})
							.fixedSize()
							.frame({.maxWidth = current ? s.caption() : 0., .alignment = Alignment::leading})
							.clipped()
							.opacity(current ? 1. : 0.);
					}
					.background()
					{
						RoundedRectangle{s.height() / 2}.fill(accent).opacity(current ? 1. : 0.);
					}
					.clipped();
				}
				.buttonStyle(Tint{tile, s.height() / 2}).inspectionID<"page.category">().help(std::string(cat.name));
			};
			return HStack({.spacing = layout.gap()})
			{
				ForEach(std::views::iota(0u, unsigned(all.size())), [](unsigned i) { return i; }, tab);
			}
			.animation({std::chrono::milliseconds(200), Curve::ease_in_out}, selected);
		}
	};
} // namespace retinue::wfgui::views
