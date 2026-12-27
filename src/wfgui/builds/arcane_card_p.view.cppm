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

module retinue.wfgui.app:arcane_card_p;
import :model;
import :style_p;
import :mod_card_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct ArcaneCard : View
	{
		CardTarget target;
		double amount, available;
		auto body() const
		{
			auto& mod = target.mod;
			auto level = lowercase(mod.rarity);
			if (level != "legendary" && level != "rare" && level != "uncommon") level = "common";
			auto scroll = ui::state<"effects">([] { return Scroll{}; })();
			auto stats = ScrollLayout{.limit = {168, std::max(36., available - 150)}, .track = 4};
			return VStack()
			{
				ZStack(Alignment::bottom)
				{
					texture("arcane-frames/" + level)
						.resizable()
						.frame({.width = 180, .height = 180})
						.frame({.width = 168, .height = 108})
						.clipped();
					thumbnail(target.art, 70).padding({.bottom = 27});
					label(mod.name, 14)
						.frame({.width = 174, .height = 25})
						.background({0x82050712}, {.cornerRadius = 5});
				}
				.height(110);
				if (amount > 0)
				{
					VStack({.spacing = 5})
					{
						if (mod.rank)
						{
							label(std::format("Rank {}", *mod.rank), 14, gold);
						}
						if (!mod.effects.empty())
						{
							ScrollView(stats, scroll)
							{
								Text(mod.effects).font(13).foregroundStyle(ink).multiline().width(162);
							};
						}
						if (!mod.compatibility.empty())
						{
							label(mod.compatibility, 12, muted).width(172);
						}
					}
					.padding(Edge::vertical, 8).reveal(amount).opacity(amount);
				}
			}
			.width(200).background(canvas, {.cornerRadius = 9});
		}
	};
} // namespace retinue::wfgui::views
