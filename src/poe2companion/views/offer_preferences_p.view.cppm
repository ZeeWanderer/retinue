module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:offer_preferences_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct TradeWindowSettings : View
	{
		auto body() const
		{
			auto& w = host().model->files.settings.inbox;
			auto option = [](std::string title, std::string value, WindowEdit action)
			{
				return HStack()
				{
					section(title, 204, ink, 13);
					Button(std::move(value), perform(&Model::change_window, action)).buttonStyle(PanelButton{174});
				};
			};
			auto value = [](std::string title, unsigned n, WindowEdit less, WindowEdit more)
			{
				return HStack()
				{
					section(title, 204, ink, 13);
					Button("-", perform(&Model::change_window, less)).buttonStyle(PanelButton{34});
					caption(std::to_string(n) + "%", pale, 14).width(106);
					Button("+", perform(&Model::change_window, more)).buttonStyle(PanelButton{34});
				};
			};
			VStack({.spacing = 6})
			{
				caption("Trade window", pale, 17, fonts::smallCaps).height(42);
				option("Show window",
					w.visibility == "with_offers" ? "With offers" :
					w.visibility == "always"      ? "Always" :
													"Hidden",
					WindowEdit::visibility);
				option("Offer layout", w.compact ? "Compact" : "Default", WindowEdit::compact);
				option("List direction", w.bottom_up ? "Bottom to top" : "Top to bottom", WindowEdit::direction);
				option("Position", w.pinned ? "Pinned" : "Movable", WindowEdit::pin);
				value("Maximum height", w.height, WindowEdit::shorter, WindowEdit::taller);
				value("Collapsed background", w.opacity, WindowEdit::fainter, WindowEdit::stronger);
				HStack({.spacing = 14})
				{
					Button("Back", perform(&Model::settings_screen, SettingsPage::offers))
						.buttonStyle(PanelButton{122});
					Button("Reset position", perform(&Model::change_window, WindowEdit::reset))
						.buttonStyle(PanelButton{174});
				}
				.padding(Edge::top, 16);
			};
		}
	};
} // namespace retinue::poe2::companion::views
