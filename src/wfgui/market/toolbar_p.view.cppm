module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:market_toolbar_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct MarketToolbar : View
	{
		double width;
		auto picker(OrderField field, double span, std::string title = {}) const
		{
			auto w = app();
			auto index = w->orders.current(field);
			if (title.empty()) title = order_choices(field)[index];
			return Button([w, field](Rect anchor) { w->order_menu(field, anchor); })
			{
				HStack({.spacing = 3})
				{
					label(title).width(span - 28);
					icon("ui/chevron-down", 13);
				}
				.frame({.width = span, .height = 30});
			}
			.buttonStyle(Tint{index ? accent : tile, 15});
		}
		static paint::Path sortArrow(bool desc)
		{
			paint::Path arrow;
			auto head = desc ? 15 : 1;
			arrow.move(8, 16 - head).line(8, head).move(2, desc ? 9 : 7).line(8, head).line(14, desc ? 9 : 7);
			return arrow;
		}
		auto body() const
		{
			auto w = app();
			auto& desk = w->orders;
			auto owner = w->account->value;
			auto status = w->presence->value;
			auto caption_for_presence = [](service::MarketPresence const& presence) -> std::string
			{
				using enum service::PresencePhase;
				switch (presence.phase)
				{
				case idle: return presence.mode == service::PresenceMode::invisible ? "Invisible" : "Off (saved)";
				case ready:
					if (presence.status)
						return std::string(order_choices(OrderField::presence)[unsigned(*presence.status)]);
					break;
				case denied: return "Denied";
				case retry: return "Retrying...";
				default: break;
				}
				return "Connecting...";
			};
			auto busy = w->market_busy();
			auto enabled = !busy && owner->unresolved.empty();
			auto selected = desk.selected().size();
			auto caption = selected ? std::to_string(selected) + " selected" : "Bulk actions";
			bool desc = desk.filter->descending;
			auto field = desk.search.bound(desk.query());
			bool empty = desk.filter->query.empty();
			auto input = width - 290;
			VStack({.spacing = 8})
			{
				HStack({.spacing = 6})
				{
					label(owner->name, 17).frame({.width = width - 366, .alignment = Alignment::leading});
					if (status)
					{
						picker(OrderField::presence, 120, caption_for_presence(*status))
							.allowsHitTesting(!busy)
							.help("While playing Warframe: " +
								  std::string(order_choices(OrderField::presence)[unsigned(status->mode)]));
					}
					else
					{
						label("Connecting...", 13, muted).width(120);
					}
					Button("New order",
						[w]
						{
							w->navigate([](Navigation& n) { n.show(Rail::market); });
							w->lookup.find();
						})
						.buttonStyle(Pill{105, true});
					tool("ui/refresh", "Refresh orders", [w] { w->refresh(); }).allowsHitTesting(!busy);
					Button("Sign out", [w, owner] { w->update({service::LogoutMarket{owner->cursor}}); })
						.buttonStyle(Pill{87})
						.allowsHitTesting(!busy);
				};
				HStack({.spacing = 8})
				{
					label("My orders", 16).frame({.width = width - 139, .alignment = Alignment::leading});
					picker(OrderField::bulk, 131, caption).allowsHitTesting(enabled && !owner->orders.empty());
				};
				HStack({.spacing = 8})
				{
					HStack()
					{
						icon("ui/search", 16).width(30);
						TextField(field, {.size = 14})
							.prompt(label("Filter orders", 14, muted))
							.focused(desk.editing)
							.frame({.width = input - 60, .height = 30, .alignment = Alignment::leading});
						ZStack()
						{
							if (!empty)
							{
								tool(
									"ui/window-close", "Clear filter",
									[w]
									{
										(void)w->orders.search.set("");
										w->orders.editing.set(true);
									},
									28);
							}
						}
						.frame({.width = 30, .height = 30});
					}
					.background(canvas, {.cornerRadius = 5}).border(desk.editing() ? ink : hover, {.cornerRadius = 5});
					picker(OrderField::side, 112);
					picker(OrderField::visibility, 162);
				};
				HStack({.spacing = 6})
				{
					picker(OrderField::category, 118);
					picker(OrderField::sort, 111);
					Button(
						[w]
						{
							auto& d = w->orders;
							d.filter.update(
								[](OrderFilter& f)
								{
									f.descending = !f.descending;
									return true;
								});
							d.rebuild(true);
						})
					{
						Path{sortArrow(desc)}
							.stroke(ink, 2)
							.frame({.width = 16, .height = 16})
							.frame({.width = 30, .height = 30});
					}
					.buttonStyle(Tint{}).help(desc ? "Descending" : "Ascending");
					picker(OrderField::stock, 138);
					label(
						std::to_string(desk.cards()->size()) + " of " + std::to_string(owner->orders.size()), 13, muted)
						.frame({.width = width - 421, .alignment = Alignment::trailing});
				};
			};
		}
	};
} // namespace retinue::wfgui::views
