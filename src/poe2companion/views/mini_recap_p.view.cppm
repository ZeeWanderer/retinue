module;
#include <string>

module retinue.poe2.companion.overlay:mini_recap_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct MiniRecap : View
	{
		static auto content(Hud::Mini const& card)
		{
			bool summary = card.page == RecapPage::summary;
			double column = summary ? 85 : card.page == RecapPage::areas ? 124 : 115;
			double size = summary ? 13 : 12;
			return VStack()
			{
				rows(card.rows,
					[=](auto& row, unsigned index)
					{
						return HStack({.spacing = 4})
						{
							caption(row.first, index ? dim : gold, size)
								.minimumScaleFactor(.82)
								.truncationMode(TruncationMode::tail)
								.frame({.width = column, .alignment = Alignment::leading})
								.clipped();
							caption(row.second, index ? ink : gold, size)
								.minimumScaleFactor(.82)
								.truncationMode(TruncationMode::tail)
								.frame({.width = 203 - column, .alignment = Alignment::trailing})
								.clipped();
						}
						.height(summary ? 22 : 18);
					});
			}
			.padding({.top = summary ? 4. : 3.})
				.frame({.width = 215, .height = 96, .alignment = Alignment::top})
				.background({0xd011110e}, {.cornerRadius = 4});
		}
		auto body() const
		{
			auto& mini = host().banner().mini;
			auto& m = host().model();
			bool arranging = m.top() == Panel::settings && m.settings_page == SettingsPage::session;
			return Group()
			{
				if (mini)
				{
					content(*mini)
						.gesture(host().drag(Panel::mini), {.isEnabled = arranging})
						.help(arranging ? "Drag to move Mini" : "");
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
