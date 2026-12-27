module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:window_title_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct WindowTitle : View
	{
		static constexpr double control = 28, center = 340;
		auto body() const
		{
			auto& m = windowState();
			auto& league = m.trade_view.draft.league;
			bool inspect = m.panel == Panel::inspect;
			auto title = inspect                  ? "PoE2 - Inspect" :
			             m.panel != Panel::market ? "PoE2 - Evaluate" :
			             m.evaluation()           ? "Market - Saved item" :
			             m.trade_view.exchange    ? "PoE2 - Exchange" :
			                                        "PoE2 - Market";
			return HStack()
			{
				ZStack()
				{
					if (!inspect)
					{
						Button(perform(&Model::show_market))
						{
							sprite("market", 16, 16);
						}
						.buttonStyle(IconButton{}).help(m.panel == Panel::market ? "Saved searches" : "Market");
					}
				}
				.frame({.width = control, .height = control});
				HStack()
				{
					caption(title);
					if (!inspect && !league.empty())
					{
						Button(pick(Picker::league))
						{
							caption(" (" + league + ")", pale);
						};
					}
				}
				.frame({.width = center, .height = control}).clipped();
				Button(perform(&Model::trade_settings))
				{
					sprite("settings", 16, 16);
				}
				.buttonStyle(IconButton{})
					.help(inspect                  ? "Settings" :
						  m.panel == Panel::market ? "Market settings" :
													 "Evaluate settings");
				closeButton(perform(&Model::close_window));
			}
			.background({0xff171512}).gesture(host().drag(m.panel));
		}
	};
} // namespace retinue::poe2::companion::views
