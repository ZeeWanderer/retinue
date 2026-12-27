module;
#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <ranges>
#include <vector>

module retinue.wfgui.app:relic_p;
import :model;
import :style_p;
import :drop_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline auto drop_row(Card const& card, unsigned start)
	{
		auto& rewards = card.relic->rewards;
		auto end = std::min(start + 3, unsigned(rewards.size()));
		return HStack({.spacing = 4})
		{
			ForEach(
				std::views::iota(start, end), [](unsigned i) { return i; },
				[w = app(), &card, &rewards](unsigned i)
				{
					auto& drop = rewards[i];
					return Drop{.reward = drop,
						.picture = drop.forma ? ui::ImageResource{} : w->image(drop.image),
						.observed = card.observed,
						.highlighted = bool(card.highlighted_rewards & (1u << i)),
						.favorite = bool(card.favorite_rewards & (1u << i))};
				});
		};
	}

	struct Relic : View
	{
		Card card;
		ui::ImageResource picture;
		Size size;
		bool owned_only{};
		Sort sort{};
		bool operator==(Relic const&) const = default;
		auto body() const
		{
			auto& row = *card.relic;
			auto rows = grades(row, owned_only);
			auto title = row.name.ends_with(" Relic") ? row.name.substr(0, row.name.size() - 6) : row.name;
			bool compact = size.width < 405;
			double spacing = compact ? 6 : 10;
			double portrait = compact ? 72 : 80;
			double price = compact ? 28 : 34;
			auto text_width = std::clamp(size.width - portrait - 2 * spacing - 2 * price - 119 - 12, 92., 152.);
			auto height = rows.size() >= 4 ? 16. : 18.;
			auto font = rows.size() >= 4 ? 12. : 13.;
			std::string comparison, detail;
			if (sort == Sort::missing && row.missing_for_mastery)
			{
				comparison = std::format("MR: {}", *row.missing_for_mastery);
				detail = std::format("{} rewards missing for mastery", *row.missing_for_mastery);
			}
			else if (card.refinement_gain)
			{
				comparison = std::format("{:+.3f}", *card.refinement_gain);
				detail = std::format(
					"{} {} per trace to Radiant", comparison, sort == Sort::platinum_gain ? "platinum" : "ducats");
			}
			return HStack({.spacing = spacing})
			{
				target_button(
					card.target(),
					thumbnail(picture, 72)
						.frame({.width = portrait, .height = 88})
						.overlay(Alignment::topLeading) {
							icon(row.vaulted ? "warframe/vaulted" : "warframe/unvaulted", 23);
						}
						.overlay(Alignment::topTrailing) {
							if (!comparison.empty())
							{
								label(comparison, 11, gold)
									.padding(Edge::horizontal, 3)
									.height(18)
									.background(canvas, {.cornerRadius = 6});
							}
							else if (card.favorite)
							{
								icon("ui/favorite_active", 15);
							}
						}
						.overlay(Alignment::bottom) {
							label(card.quantity ? "x" + amount(*card.quantity) : "?", 15)
								.padding(Edge::horizontal, 5)
								.height(20)
								.background({0xad000000}, {.cornerRadius = 9});
						},
					detail)
					.inspectionID<"page.item">();
				VStack()
				{
					HStack()
					{
						label(title, 18).frame({.width = text_width, .height = 23, .alignment = Alignment::leading});
						icon("warframe/platinum", 19).width(price);
						icon("warframe/ducats", 19).width(price);
					};
					ForEach(
						std::views::iota(0u, unsigned(rows.size())), [](unsigned i) { return i; },
						[text_width, font, height, price, observed = card.observed, &rows, sort = sort,
							gain = card.refinement_gain](unsigned i)
						{
							auto& grade = rows[i];
							auto name = (observed ? amount(grade.owned) + "x " : "") + std::string(grade.name);
							bool selected =
								gain && gain == (sort == Sort::platinum_gain ? grade.platinum_gain : grade.ducat_gain);
							return HStack()
							{
								label(name, font, selected ? gold : ink)
									.frame({.width = text_width, .alignment = Alignment::leading});
								label(grade.platinum ? std::to_string(*grade.platinum) : "-", font).width(price);
								label(grade.ducats ? std::to_string(*grade.ducats) : "-", font).width(price);
							}
							.height(height);
						});
				};
				VStack({.spacing = 4})
				{
					if (row.rewards.empty())
					{
						label("Rewards unavailable", 12, muted).width(119);
					}
					else
					{
						drop_row(card, 0);
						if (row.rewards.size() > 3)
						{
							drop_row(card, 3);
						}
					}
				}
				.width(119);
			}
			.frame({.width = size.width, .height = size.height})
				.onContextMenu(item_menu(card.target()))
				.inspectionID<"page.card">()
				.background(tile, {.cornerRadius = 12});
		}
	};
} // namespace retinue::wfgui::views
