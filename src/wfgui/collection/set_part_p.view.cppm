module;
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <utility>

module retinue.wfgui.app:set_part_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct SetPart : View
	{
		ItemTarget item;
		ui::ImageResource picture;
		std::uint64_t owned;
		unsigned required;

		auto body() const
		{
			auto w = app();
			bool enough = owned >= required;
			auto side = enough ? service::OrderSide::buy : service::OrderSide::sell;
			return Button([w, item = item, side] { w->prices(item, side); })
			{
				material(picture, 35, enough).overlay(Alignment::bottomTrailing)
				{
					label(amount(owned), 12)
						.padding(Edge::horizontal, 4)
						.height(18)
						.background(canvas, {.cornerRadius = 9})
						.offset({3, 2});
				};
			}
			.onContextMenu([w, item = item](Rect box) { w->popup(item, box); })
				.buttonStyle(Tint{.radius = 17.5})
				.help(std::format(
					"{} | {} / {} | {}", item.name, owned, required, enough ? "View buyers" : "View sellers"));
		}
	};
} // namespace retinue::wfgui::views
