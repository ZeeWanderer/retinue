module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:equipment_p;
import :model;
import :style_p;
import :part_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Equipment : View
	{
		Card card;
		ui::ImageResource picture;

		static std::string equipment_hint(service::Arsenal::Item const& item, bool mastered)
		{
			auto hint = item.name;
			if (mastered) hint += " | Mastered";
			if (item.prime && item.vaulted) hint += *item.vaulted ? " | Vaulted" : " | Unvaulted";
			if (item.subsumed) hint += " | Subsumed";
			if (item.pending) hint += " | In progress";
			return hint;
		}

		auto body() const
		{
			auto w = app();
			auto& item = *card.equipment;
			auto& stock = w->arsenal->value;
			auto rank = stock && stock->profile ? stock->profile->level : std::nullopt;
			constexpr double partsWidth = 133, gap = 7;
			bool owned = card.quantity.value_or(0) > 0;
			bool mastered = card.quantity && item.rank_limit && item.rank >= item.rank_limit;
			auto hint = equipment_hint(item, mastered);
			ZStack()
			{
				RoundedRectangle{12}.fill(owned ? Color{0xff283e3a} : tile);
				VStack({.spacing = 4})
				{
					ZStack()
					{
						label(item.name, 20)
							.help(hint)
							.padding({.trailing = mastered ? 24. : 0., .leading = 28})
							.overlay(Alignment::leading)
						{
							star(item.id);
						}
						.overlay(Alignment::trailing)
						{
							if (mastered)
							{
								icon("warframe/mastered", 22);
							}
						}
						.padding(Edge::horizontal, 25);
						HStack()
						{
							if (item.pending)
							{
								icon("ui/pending", 18);
							}
							Spacer();
							if (item.prime && item.vaulted.has_value())
							{
								icon(*item.vaulted ? "warframe/vaulted" : "warframe/unvaulted", 22);
							}
						}
						.allowsHitTesting(false);
					}
					.height(29);
					ZStack(Alignment::trailing)
					{
						target_button(
							card.target(),
							HStack() {
								Spacer();
								thumbnail(picture, 94);
								Spacer();
							}
								.overlay(Alignment::bottomTrailing) {
									if (item.subsumed)
									{
										icon("warframe/helminth", 25);
									}
								}
								.overlay(Alignment::bottomLeading) {
									if (rank && item.mastery > *rank)
									{
										label("MR " + std::to_string(item.mastery), 12)
											.padding(4)
											.background(canvas, {.cornerRadius = 9});
									}
								},
							hint)
							.padding({.trailing = partsWidth + gap});
						VStack({.spacing = 8})
						{
							if (item.components.empty())
							{
								label(item.type, 13, muted);
							}
							else
							{
								part_row(card, 0, 39, 8);
							}
							if (item.components.size() > 3)
							{
								part_row(card, 3, 39, 8);
							}
						}
						.frame({.width = partsWidth, .height = 94});
					}
					.height(94);
				}
				.padding(Edge::horizontal, 9);
			}
			.onContextMenu(item_menu(card.target()))
				.inspectionID<"page.card">()
				.innerShadow(owned ? Color{0xa8006a03} : Color{0}, {.blur = 7, .spread = 3, .cornerRadius = 12})
				.border(card.favorite ? gold : Color{0}, {.cornerRadius = 12});
		}
	};
} // namespace retinue::wfgui::views
