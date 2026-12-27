module;
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:entry_order_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct EntryMoves : View
	{
		EntryList list;
		auto body() const
		{
			auto order = host().model().entry_order(list);
			auto move = [&](bool up)
			{
				return Button(up ? "Move up" : "Move down", perform(&Model::move_entry, list, up))
				    .buttonStyle(PanelButton{112, ink, dim})
				    .disabled(!order.movable(up));
			};
			return Group()
			{
				if (order.count > 1)
				{
					HStack({.spacing = 6})
					{
						move(true);
						caption(std::format("{} of {}", order.index + 1, order.count), dim)
							.frame({.width = 94, .height = 24});
						move(false);
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
