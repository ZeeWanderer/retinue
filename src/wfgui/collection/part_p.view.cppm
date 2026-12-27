module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <cmath>
#include <numbers>
#include <ranges>

module retinue.wfgui.app:part_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline auto matching_part(double side)
	{
		paint::Path dots;
		for (unsigned i = 0; i < 24; ++i)
		{
			auto angle = i * std::numbers::pi / 12;
			auto x = side / 2 + (side / 2 - 1) * std::cos(angle);
			auto y = side / 2 + (side / 2 - 1) * std::sin(angle);
			dots.move(x - 1, y)
				.quad(x - 1, y - 1, x, y - 1)
				.quad(x + 1, y - 1, x + 1, y)
				.quad(x + 1, y + 1, x, y + 1)
				.quad(x - 1, y + 1, x - 1, y)
				.close();
		}
		return Path{std::move(dots)}.fill({0xfff0c95a}).frame({.width = side, .height = side});
	}

	struct Part : View
	{
		ItemActions actions;
		ui::ImageResource image;
		bool highlighted{};
		double side{};
		bool operator==(Part const&) const = default;
		auto body() const
		{
			auto w = app();
			auto& part = *actions.ingredient;
			bool ready = part.observed && (part.owned >= part.required || part.blueprints);
			auto menu = [w, actions = actions](Rect box)
			{
				w->popup(actions, box);
			};
			auto activate = [w, actions = actions](Rect box)
			{
				if (actions.marketable()) w->prices(actions.item, actions.side());
				else w->popup(actions, box);
			};
			auto badge = std::min(21., side * .55);
			return Button(activate)
			{
				material(image, side, ready).overlay()
				{
					if (highlighted)
					{
						matching_part(side);
					}
				}
				.overlay(Alignment::topTrailing)
				{
					if (w->favorite(actions.item.id))
					{
						icon("ui/favorite_active", 15);
					}
				}
				.overlay(Alignment::bottomTrailing)
				{
					if (part.observed && part.owned)
					{
						label(amount(part.owned), 12)
							.frame({.maxWidth = side - (part.owned_relic ? badge : 4.)})
							.padding(Edge::horizontal, 3)
							.height(17)
							.background({0xc0000000}, {.cornerRadius = 9})
							.offset({3, 3});
					}
				};
			}
			.onContextMenu(menu)
				.buttonStyle(Tint{.radius = side / 2})
				.inspectionID<"page.part">()
				.help(actions.hint())
				.overlay(Alignment::bottomLeading)
			{
				if (part.owned_relic)
				{
					Button([w, target = actions.item] { w->drops(Family::all, target, true); })
					{
						icon("ui/fissure", badge - 5)
							.frame({.width = badge, .height = badge})
							.border({0xffcfb020}, {.width = 1.5, .cornerRadius = badge / 2});
					}
					.onContextMenu(menu)
						.buttonStyle(Tint{{0xff164a4b}, badge / 2})
						.help("Show this reward in Relic Planner")
						.offset({-2, 3});
				}
			};
		}
	};

	inline auto part_row(Card const& card, unsigned start, double side, double gap)
	{
		auto w = app();
		auto end = std::min(start + 3, unsigned(card.equipment->components.size()));
		return HStack({.spacing = gap})
		{
			ForEach(
				std::views::iota(start, end), [](unsigned i) { return i; },
				[w, &card, side](unsigned i)
				{
					return Part{.actions = ItemActions::part(card, i),
						.image = w->image(card.equipment->components[i].image),
						.highlighted = bool(card.highlighted_parts & (1u << i)),
						.side = side};
				});
		};
	}
} // namespace retinue::wfgui::views
