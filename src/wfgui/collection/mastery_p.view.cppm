module;
#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>

module retinue.wfgui.app:mastery_p;
import :model;
import :style_p;
import :part_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Mastery : View
	{
		Card card;
		ui::ImageResource picture;
		Size size;
		bool operator==(Mastery const&) const = default;

		auto body() const
		{
			auto& item = *card.equipment;
			auto middle = size.width - 201;
			auto xp = (item.rank_limit - item.rank) * item.mastery_per_rank;
			auto percent = 100 * card.probability;
			return HStack({.spacing = 4})
			{
				target_button(
					card.target(),
					thumbnail(picture, 72).overlay(Alignment::bottom) {
						label(std::format("+{} XP", xp), 14)
							.frame({.width = 72, .height = 21})
							.background({0xad000000}, {.cornerRadius = 5});
					})
					.inspectionID<"page.item">();
				VStack({.spacing = 6})
				{
					HStack()
					{
						star(item.id);
						target_button(card.target(), label(item.name, 17).width(middle - 26));
					};
					if (item.owned)
					{
						label(std::format("Level {}/{}", item.rank, item.rank_limit), 15, muted);
					}
					else
					{
						HStack({.spacing = 12})
						{
							counter("ui/nav_relic",
								percent == 0 ? "0%" :
								percent < 1  ? std::format("{:.2f}%", percent) :
											   std::format("{:.1f}%", percent),
								15)
								.help("Estimated chance from your relics");
							counter("warframe/platinum", card.platinum ? amount(*card.platinum) : "-", 15)
								.help("Estimated cost of missing tradable parts");
						};
					}
				}
				.width(middle);
				ZStack()
				{
					if (item.owned)
					{
						HStack({.spacing = 4})
						{
							icon("warframe/owned", 20);
							label("Owned", 14, green);
						};
					}
					else
					{
						VStack({.spacing = 4})
						{
							part_row(card, 0, 30, 4);
							if (item.components.size() > 3)
							{
								part_row(card, 3, 30, 4);
							}
						};
					}
				}
				.width(105);
			}
			.frame({.width = size.width, .height = size.height})
				.onContextMenu(item_menu(card.target()))
				.inspectionID<"page.card">()
				.background(tile, {.cornerRadius = 12});
		}
	};
} // namespace retinue::wfgui::views
