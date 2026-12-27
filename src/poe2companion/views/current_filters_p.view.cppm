module;
#include <span>
#include <string>
#include <string_view>

module retinue.poe2.companion.overlay:current_filters_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct CurrentFilters : View
	{
		auto body() const
		{
			auto& t = windowState().trade_view;
			return VStack({.spacing = 6})
			{
				section("Current search", 264, pale);
				dropdown(option_label(t, Picker::status), Picker::status, 264, 24);
				dropdown(option_label(t, Picker::currency), Picker::currency, 264, 24);
				if (!t.exchange)
				{
					dropdown(option_label(t, Picker::indexed), Picker::indexed, 264, 24);
					if (t.item && !t.item->base_required)
					{
						Button(t.draft.omit_base ? "Match item base: off" : "Match item base: on",
							perform(&Model::toggle_base))
							.buttonStyle(PanelButton{264});
					}
					Button("Clear selected modifiers", perform(&Model::clear_modifiers)).buttonStyle(PanelButton{264});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
