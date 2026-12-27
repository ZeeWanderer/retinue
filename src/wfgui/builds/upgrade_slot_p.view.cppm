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

		auto body() const
		{
			auto w = app();
			auto art = w->image(mod.image);
			auto span = std::min(200., std::max(1., width - 4));
			CardTarget card{mod, art, span, polarity};
			auto title = mod.slot;
			if (!title.empty())
			{
				title.front() = char(std::toupper(static_cast<unsigned char>(title.front())));
				std::ranges::replace(title, '-', ' ');
			}
			auto symbol = lowercase(polarity);
			auto shape = role == "arcane" ? "arcane-frames/empty" : "mod-slots/empty";
			bool empty = mod.name.empty();
			bool special = role == "aura" || role == "exilus" || role == "stance";
			auto rank = mod.rank ? std::format("Rank {}", *mod.rank) : "";
			return VStack({.spacing = 2})
			{
				HStack({.spacing = 5})
				{
					label(title, 12, muted);
					if (!symbol.empty() && symbol != "none")
					{
						icon(polarity_icon(symbol), 13).help(polarity);
					}
					if (!empty && !rank.empty())
					{
						label(rank, 12, gold);
					}
				}
				.frame({.width = width, .height = 17}).clipped();
				if (empty)
				{
					ZStack()
					{
						texture(shape).scaledToFit();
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
