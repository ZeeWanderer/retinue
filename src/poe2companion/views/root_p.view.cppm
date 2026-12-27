module;
#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:root_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :game_hud_p;
import :afk_recap_p;
import :tutorial_tip_p;
import :wheel_p;
import :inbox_p;
import :action_feedback_p;
import :listing_notices_p;
import :floating_panel_p;
import :panel_style_p;
import :auxiliary_p;
import :option_menu_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Root : View
	{
		double width, height;
		bool returning_hud;
		auto body() const
		{
			auto& m = host().model();
			auto& hud = host().banner();
			auto fit = overlay_scale(width, height, m.files.settings.scale);
			auto w = width / fit, h = height / fit;
			auto target = m.located();
			auto marker = target ? target->marker(width, height) : std::nullopt;
			return ZStack(Alignment::topLeading)
			{
				GameHud{.width = w, .height = h, .returning = returning_hud};
				if (marker)
				{
					Rectangle{}
						.fill(Color{})
						.frame({.width = marker->width / fit, .height = marker->height / fit})
						.border(selected, {.width = std::max(1., marker->width / 16) / fit})
						.padding({.top = marker->y / fit, .leading = marker->x / fit})
						.allowsHitTesting(false);
				}
				if (!hud.line.empty())
				{
					Text(hud.line)
						.font(14)
						.foregroundStyle(ink)
						.padding(7)
						.background({0xb90c0b08}, {.cornerRadius = 3})
						.padding(14)
						.allowsHitTesting(false);
				}
				if (m.tutorial.active && m.top() == Panel::hidden)
				{
					TutorialTip{.tip = *m.tutorial.active, .width = w, .height = h};
				}
				ListingNotices{}
					.padding(Edge::trailing, 10)
					.frame({.width = std::min(w, (w + 2.4 * h) / 2),
						.height = h * .7,
						.alignment = Alignment::bottomTrailing})
					.allowsHitTesting(false);
				if (m.show_offers())
				{
					Inbox{.width = w, .height = h};
				}
				if (m.wheel)
				{
					ShortcutWheel{.width = w, .height = h};
				}
				else if (m.top() != Panel::hidden)
				{
					WindowGroup({w, h})
					{
						WindowStack(
							m.window_order(), [](Panel panel) { return perform(&Model::activate, panel); },
							[&](Panel panel)
							{
								auto placement = panel_placement(panel, m, {w, h});
								return Window(host().position(panel), placement)
								{
									if (panel == Panel::evaluate || panel == Panel::inspect || panel == Panel::market)
									{
										FloatingPanel{}.environment<WindowPane>(
											panel == Panel::market ? Pane::market : Pane::primary);
									}
									else if (is_recap(panel))
									{
										AfkRecap{.panel = panel, .width = placement.minimumSize.width};
									}
									else
									{
										Auxiliary{.panel = panel};
									}
								};
							})
							.covered(m.item_menu(), perform(&Model::dismiss_layer));
						if (m.item_menu())
						{
							Popover({m.front().anchor}, OptionMenu::preferred(m), AnchorSpace::screen)
							{
								OptionMenu{};
							};
						}
					};
				}
				if (!m.show_offers() && !m.wheel)
				{
					ActionFeedback{.width = w, .height = h};
				}
				HelpOverlay(std::chrono::milliseconds(400),
					[w, h](std::string const& text, Rect anchor)
					{
						auto size = std::min({w, 340., 20. + 7 * text.size()});
						auto box =
							PopoverPlacement{anchor, HorizontalAlignment::center, 5}.resolve({0, 0, w, h}, {size, 26});
						return caption(text, ink)
						    .minimumScaleFactor(.78)
						    .frame({.width = size, .height = 26})
						    .clipped()
						    .background(paper, {.cornerRadius = 3})
						    .border(brass, {.cornerRadius = 3})
						    .padding({.top = box.y, .leading = box.x});
					});
			}
			.layoutScale(fit).frame({.width = width, .height = height, .alignment = Alignment::topLeading}).clipped();
		}
	};
} // namespace retinue::poe2::companion::views
