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

module retinue.wfgui.app:filter_menu_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct FilterStyle
	{
		bool selected, enabled;
		auto body(Text text, ButtonState state) const
		{
			return std::move(text)
			    .font(14)
			    .foregroundStyle(enabled ? ink : muted)
			    .frame({.width = 117, .height = 32})
			    .background(state.isPressed ? bright :
							selected        ? accent :
							state.isHovered ? hover :
											  tile,
					{.cornerRadius = 16})
			    .border(state.isKeyboardFocused ? Color{0xffb19afa} :
						state.isHovered         ? muted :
												  Color{0xff5e44af},
					{.width = 2, .cornerRadius = 16});
		}
	};

	struct FilterMenu : View
	{
		FilterSheet sheet;
		auto body() const
		{
			static constexpr std::array titles{"Type", "Mastery", "Owned", "Vaulted", "Ready to build",
				"Enough mastery", "Used for crafting", "Favorite", "Contains archon shards", "Incarnon",
				"More than one copy", "Set completion", "All parts", "All gear", "10+ copies", "Equipped", "Max rank"};
			auto w = app();
			auto m = &w->collection(sheet.page);
			auto rows = facets(sheet.page, sheet.category);
			bool any = m->active_filters(sheet.page);
			auto clear = FilterSheet::choice(rows.size(), true);
			auto box = sheet.box;
			auto row = [w, m, rows](unsigned index)
			{
				auto facet = rows[index];
				bool enabled = w->filter_available(facet);
				auto title = enabled ? titles[unsigned(facet)] : "Enough mastery (unknown)";
				auto choice = [w, m, index, facet, enabled](bool yes)
				{
					auto id = FilterSheet::choice(index, yes);
					bool selected = m->filter->options[unsigned(facet)] == yes;
					auto name = facet == Facet::prime    ? (yes ? "Prime" : "Normal") :
					            facet == Facet::mastered ? (yes ? "Mastered" : "Unmastered") :
					            facet == Facet::complete ? (yes ? "Complete" : "Incomplete") :
					                                       (yes ? "Yes" : "No");
					return Button(name, [w, id] { w->choose_filter(id); })
					    .buttonStyle(FilterStyle{selected, enabled})
					    .focused(m->filterFocus, id)
					    .allowsHitTesting(enabled);
				};
				return VStack({.spacing = 4})
				{
					label(title, 15, enabled ? ink : muted).height(19);
					HStack({.spacing = 10})
					{
						choice(true);
						choice(false);
					};
				}
				.frame({.width = 244, .height = FilterSheet::row, .alignment = Alignment::top})
					.scrollTarget(FilterSheet::choice(index, true));
			};
			return VStack()
			{
				HStack()
				{
					label("Filters", 16);
					Spacer();
					tool(
						"ui/window-close", "Close filters", [w] { w->choose_filter(FilterSheet::close); }, 32)
						.focused(m->filterFocus, FilterSheet::close);
				}
				.frame({.width = box.width - 16, .height = 40}).padding({.trailing = 4, .leading = 12});
				ScrollView({.limit = {box.width - 20, box.height - FilterSheet::chrome},
							   .track = 4,
							   .thumb = {0xff727b92},
							   .indicator = {.minimumLength = 24, .jumpToClick = true}},
					m->filterScroll)
				{
					VStack()
					{
						ForEach(std::views::iota(0u, unsigned(rows.size())), [](unsigned i) { return i; }, row);
					};
				}
				.padding({.trailing = 8, .leading = 12});
				Button([w, clear] { w->choose_filter(clear); })
				{
					label("Clear filters", 14, any ? ink : muted).frame({.width = box.width - 24, .height = 30});
				}
				.buttonStyle(Tint{tile, 15})
					.focused(m->filterFocus, clear)
					.allowsHitTesting(any)
					.padding({.top = 6, .bottom = 12});
			}
			.frame({.width = box.width, .height = box.height})
				.background(panel, {.cornerRadius = 10})
				.inspectionID<"page.filters">()
				.border({0xff828c9e}, {.cornerRadius = 10})
				.blocksPointerEvents()
				.padding({.top = box.y, .leading = box.x});
		}
	};
} // namespace retinue::wfgui::views
