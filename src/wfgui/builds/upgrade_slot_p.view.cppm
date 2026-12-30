module;
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:upgrade_slot_p;
import :model;
import :style_p;
import :card_face_p;
import :mod_card_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct UpgradeSlot : View
	{
		SavedMember::Mod mod;
		std::string polarity, role;
		double width;
		bool locked;

		static std::string slot_title(std::string title)
		{
			if (title.empty()) return title;
			title.front() = char(std::toupper(static_cast<unsigned char>(title.front())));
			std::ranges::replace(title, '-', ' ');
			return title;
		}

		auto body() const
		{
			auto w = app();
			auto art = w->image(mod.image);
			auto span = std::min(200., std::max(1., width - 4));
			CardTarget card{mod, art, span, polarity};
			bool empty = mod.name.empty();
			VStack({.spacing = 2})
			{
				HStack({.spacing = 5})
				{
					label(slot_title(mod.slot), 12, muted);
					auto symbol = lowercase(polarity);
					if (!symbol.empty() && symbol != "none")
					{
						icon(polarity_icon(symbol), 13).help(polarity);
					}
					if (!empty && mod.rank)
					{
						label(std::format("Rank {}", *mod.rank), 12, gold);
					}
				}
				.frame({.width = width, .height = 17}).clipped();
				if (empty)
				{
					ZStack()
					{
						texture(role == "arcane" ? "arcane-frames/empty" : "mod-slots/empty").scaledToFit();
						bool special = role == "aura" || role == "exilus" || role == "stance";
						if (special && !locked)
						{
							icon("mod-slots/" + role, 22);
						}
						else
						{
							label(locked ? "Locked" : "Empty", 13, muted);
						}
					}
					.frame({.width = span * .92, .height = span * .55});
				}
				else
				{
					CardFace{.target = card, .width = span}.hoverSource(w->card, card).inspectionID<"build.slot">();
				}
			}
			.width(width);
		}
	};
} // namespace retinue::wfgui::views
