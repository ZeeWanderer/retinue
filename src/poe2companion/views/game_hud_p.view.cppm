module;
#include <chrono>
#include <string>

module retinue.poe2.companion.overlay:game_hud_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :mini_recap_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct GameHud : View
	{
		double width, height;
		bool returning;
		auto body() const
		{
			auto& hud = host().banner();
			Animation fade{.duration = std::chrono::milliseconds(150), .initial = returning};
			ZStack(Alignment::topLeading)
			{
				Group()
				{
					if (hud.corner)
					{
						Button(perform(&Model::shortcut, Shortcut::hud))
						{
							sprite("settings", 16, 16);
						}
						.buttonStyle(IconButton{.floating = true})
							.padding(8)
							.frame({.width = width, .alignment = Alignment::topTrailing});
					}
				}
				.animation(fade, hud.corner);
				Group()
				{
					if (hud.mini)
					{
						WindowGroup({width, height})
						{
							Window(host().position(Panel::mini),
								{.minimumSize = {215, 121}, .alignment = Alignment::top, .insets = {.top = 8}})
							{
								MiniRecap{};
							};
						};
					}
				}
				.animation(fade, hud.mini.has_value());
				Group()
				{
					if (!hud.experience.empty())
					{
						caption(hud.experience, {0xffeddab5}, 12, fonts::semibold)
							.padding(Edge::horizontal, 8)
							.height(21)
							.background({0xb90c0b08}, {.cornerRadius = 3})
							.padding({.bottom = 18})
							.frame({.width = width, .height = height, .alignment = Alignment::bottom})
							.allowsHitTesting(false);
					}
				}
				.animation(fade, !hud.experience.empty());
			};
		}
	};
} // namespace retinue::poe2::companion::views
