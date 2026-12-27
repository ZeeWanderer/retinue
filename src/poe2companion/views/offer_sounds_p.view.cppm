module;
#include <format>
#include <string_view>

module retinue.poe2.companion.overlay:offer_sounds_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct OfferSounds : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& w = m.files.settings.inbox;
			auto row = [](std::string_view title, Cue kind, bool enabled, unsigned volume)
			{
				auto edit = [&](SoundEdit change)
				{
					return perform(&Model::change_sound, kind, change);
				};
				bool audible = enabled && volume;
				return HStack({.spacing = 4})
				{
					Button(std::format("{}: {}", title, audible ? "on" : "off"), edit(SoundEdit::toggle))
						.buttonStyle(PanelButton{188, audible ? pale : ink});
					Button("-", edit(SoundEdit::softer)).buttonStyle(PanelButton{32}).disabled(volume == 0);
					caption(std::format("{}%", volume), enabled ? ink : dim).width(54);
					Button("+", edit(SoundEdit::louder)).buttonStyle(PanelButton{32}).disabled(volume >= 100);
					Button("Play", edit(SoundEdit::preview)).buttonStyle(PanelButton{68, ink, dim}).disabled(!audible);
				};
			};
			return VStack({.spacing = 4})
			{
				row("Incoming offer", Cue::request, w.request_sound, w.request_volume);
				row("Buyer arrived", Cue::arrival, w.arrival_sound, w.arrival_volume);
				if (m.sound_unavailable)
				{
					caption("Desktop notification sound unavailable", dim);
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
