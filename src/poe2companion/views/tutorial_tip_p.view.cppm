module;
#include <algorithm>
#include <array>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:tutorial_tip_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct TutorialTip : View
	{
		Tip tip;
		double width, height;

		auto body() const
		{
			struct Prompt
			{
				Shortcut key;
				char const* before;
				char const* after;
			};
			static constexpr std::array prompts{
				Prompt{Shortcut::evaluate, "Hover an item and press", "to check its price."},
				Prompt{Shortcut::inspect, "Hover a Waystone and press", "to check for dangerous modifiers."},
				Prompt{Shortcut::market, "Press", "for favorites and live searches."},
				Prompt{Shortcut::evaluate, "Press", "to check item prices."},
				Prompt{Shortcut::inspect, "Hover a weapon and press", "to check its damage per second."}};
			auto prompt = prompts[unsigned(tip)];
			auto key = host().model->files.settings.keys[unsigned(prompt.key)];
			auto cap = [](std::string label)
			{
				return caption(std::move(label), ink, 12, fonts::bold)
				    .height(24)
				    .padding(Edge::horizontal, 7)
				    .background({0xff24221d}, {.cornerRadius = 3})
				    .border({0xff34322b}, {.cornerRadius = 3});
			};

			// The game centers its play area on ultrawide screens. Inventory and
			// stash scale with that area, independently of the companion zoom.
			constexpr double card = 244;
			auto inset = std::max(0., (width - 2.4 * height) / 2);
			auto side = height * 8 / 13;
			bool inventory = tip == Tip::inventory || tip == Tip::waystone;
			auto x = tip == Tip::market ? inset + side : width - inset - card - (inventory ? side : 0.);
			auto y = tip == Tip::market ? height / 12.272 : 0.;
			auto region = inventory ? height / 1.862 : height - y;
			auto alignment = inventory ? Alignment::bottom : tip == Tip::market ? Alignment::top : Alignment::center;
			VStack()
			{
				HStack()
				{
					caption("Retinue - Tip").width(card - 28);
					closeButton(perform(&Model::dismiss_tip, tip));
				};
				HFlow({.spacing = 4, .lineSpacing = 3})
				{
					caption(prompt.before, ink);
					HStack({.spacing = 4})
					{
						if (key.control)
						{
							cap("CTRL");
							caption("+", ink);
						}
						if (key.alt)
						{
							cap("ALT");
							caption("+", ink);
						}
						if (key.shift)
						{
							cap("SHIFT");
							caption("+", ink);
						}
						cap(key_name({key.symbol}));
					};
					caption(prompt.after, ink);
				}
				.frame({.width = card - 24, .alignment = Alignment::leading}).padding({.top = 10, .bottom = 13});
			}
			.background({0xff161512})
				.frame({.height = region, .alignment = alignment})
				.padding({.top = y, .leading = std::clamp(x, 0., width - card)});
		}
	};
} // namespace retinue::poe2::companion::views
