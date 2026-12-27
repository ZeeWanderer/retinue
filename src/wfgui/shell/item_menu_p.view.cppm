module;
#include <algorithm>
#include <format>
#include <vector>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:item_menu_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct ItemMenu : View
	{
		ItemActions actions;
		Rect anchor;
		Size area;

		auto body() const
		{
			auto w = app();
			auto& part = actions.ingredient;
			bool favorite = w->favorite(actions.item.id);
			auto options = actions.choices();
			auto row = [w, favorite, selected = actions.selected](ItemAction action)
			{
				auto title = action == ItemAction::favorite ?
				                 (favorite ? "Remove from favourites" : "Add to favourites") :
				             action == ItemAction::foundry ? "Show in Foundry" :
				             action == ItemAction::relics  ? "Show in Relic Planner" :
				                                             "View market listings";
				return Button([w, action] { w->choose_item(action); })
				{
					label(title, 14)
						.frame({.width = 290, .height = 32, .alignment = Alignment::leading})
						.padding(Edge::horizontal, 9);
				}
				.buttonStyle(Tint{action == selected ? tile : Color{}, 4});
			};
			return VStack({.spacing = 4})
			{
				VStack({.spacing = 2, .alignment = HorizontalAlignment::leading})
				{
					Text(actions.item.name)
						.font(15)
						.foregroundStyle(ink)
						.multiline()
						.frame({.width = 296, .alignment = Alignment::leading});
					if (part)
					{
						if (part->observed)
						{
							label(std::format("{} owned / {} required", part->owned, part->required), 13, muted);
							if (part->blueprints)
							{
								label(std::format("{} {} owned", part->blueprints,
										  part->blueprints == 1 ? "blueprint" : "blueprints"),
									13, muted);
							}
							if (part->owned_relic)
							{
								label("In owned relics", 13, muted);
							}
						}
						else
						{
							label(std::format("{} required", part->required), 13, muted);
						}
					}
				}
				.frame({.width = 296, .alignment = Alignment::leading}).padding(Edge::vertical, 5);
				Rectangle{}.fill(hover).frame({.width = 304, .height = 1});
				VStack()
				{
					ForEach(options, [](ItemAction a) { return unsigned(a); }, row);
				};
			}
			.padding(6)
				.background(canvas, {.cornerRadius = 8})
				.border(hover, {.cornerRadius = 8})
				.inspectionID<"page.menu">()
				.blocksPointerEvents()
				.anchored({anchor, HorizontalAlignment::leading, 2}, area, 8);
		}
	};
} // namespace retinue::wfgui::views
