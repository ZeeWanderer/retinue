module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:floating_panel_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :market_p;
import :evaluate_p;
import :comparison_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct FloatingPanel : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& t = windowState().trade_view;
			auto& window = currentWindow();
			auto [x, y, _, available] = window.available;
			bool active = m.top() == windowState().panel;
			// The preview replaces the range rail beside the card, not beside the window.
			constexpr double card = 424, top = 32;
			auto right = window.screen.width - x - card;
			bool place_right = right >= Comparison::width || right >= x;
			auto compare_scale = std::clamp((place_right ? right : x) / Comparison::width, 0., 1.);
			auto side = place_right ? x + card : x - Comparison::width * compare_scale;
			return ZStack(Alignment::topLeading)
			{
				if (windowState().item())
				{
					Evaluate{.available = available};
				}
				else
				{
					Market{.available = available};
				}
				if (t.results && t.expanded && !t.exchange && !windowState().detail && active &&
					t.picker == Picker::none && compare_scale > 0)
				{
					Comparison{.height = (available - top) / compare_scale}
						.layoutScale(compare_scale)
						.offset({side - x, top});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
