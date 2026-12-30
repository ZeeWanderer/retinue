module;
#include <cmath>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:item_title_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :item_style_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ItemTitle : View
	{
		std::optional<unsigned> listing{};
		auto body() const
		{
			auto& t = windowState().trade_view;
			static const trade::Item placeholder{};
			bool pending = !listing && !t.item;
			auto& item = pending ? placeholder : shown_item(t, listing);
			auto [frame, color] = style(item.rarity);
			auto& title = listing ? item.name : t.item_name();
			bool two =
				(!listing || item.rarity == "Unique") && !title.empty() && !item.base.empty() && title != item.base;
			auto name = two && (frame == "rare" || frame == "unique") ? frame + "-double" : frame;
			double h = two ? 54. : 34.;
			double w = two ? 44. : 29.;
			ZStack()
			{
				HStack()
				{
					auto count = unsigned(std::ceil(400 / w)) | 1u;
					ForEach(count)
					{
						(unsigned) in
						sprite(name + "-center", w, h);
					};
				}
				.frame({.width = 400, .height = h}).clipped();
				HStack()
				{
					sprite(name + "-left", w, h);
					Spacer();
					sprite(name + "-right", w, h);
				}
				.width(400);
				VStack()
				{
					if (two)
					{
						caption(title, color, 18, fonts::smallCaps).minimumScaleFactor(.72).height(22);
					}
					if (pending)
					{
						caption(windowState().panel == Panel::inspect ? "Item inspection" : "Item evaluation", color,
							18, fonts::smallCaps)
							.height(22);
					}
					else
					{
						Button(perform(&Model::toggle_base))
						{
							caption(item.base.empty() ? title : item.base, color, 18, fonts::smallCaps)
								.minimumScaleFactor(.72);
						}
						.buttonStyle(
							ItemChoice{!listing && windowState().evaluation() && !t.draft.omit_base, 400 - 2 * w, 22})
							.allowsHitTesting(!listing && !item.base_required && windowState().evaluation());
					}
				}
				.frame({.width = (400 - 2 * w), .height = h}).clipped();
			};
		}
	};
} // namespace retinue::poe2::companion::views
