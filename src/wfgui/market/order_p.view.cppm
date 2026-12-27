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

module retinue.wfgui.app:order_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OrderRow : View
	{
		OrderCard card;
		ui::ImageResource picture;
		double width;
		bool editable;

		auto body() const
		{
			auto w = app();
			auto& row = card.row;
			auto& target = card.target;
			auto detail = order_detail(row);
			auto sell = row.side == service::OrderSide::sell;
			auto count = card.owned ? std::to_string(*card.owned) : "--";
			auto chosen = w->orders.selected().contains(row.id);
			auto quotes = w->orders.comparisons();
			auto price = std::string(target.slug.empty() ? "--" : "...");
			if (quotes && quotes->contains(row.id))
			{
				auto value = quotes->at(row.id);
				price = value ? std::to_string(*value) : "--";
			}
			auto list = [w, target, lot = row.per_trade.value_or(1)]
			{
				w->prices(target, service::OrderSide::sell, lot);
			};
			auto warning = card.missing();
			return VStack()
			{
				HStack()
				{
					tool(
						row.visible ? "market/wfgui-eye" : "market/wfgui-eye-off",
						row.visible ? "Hide order" : "Make order public", [w, row] { w->quick_change(row, false); }, 28)
						.allowsHitTesting(editable);
					label(target.name, 15)
						.frame({.width = width - 156, .alignment = Alignment::leading})
						.help(target.name);
					Button([w, id = row.id] { w->orders.toggle(id); })
					{
						ZStack()
						{
							if (chosen)
							{
								icon("market/wfgui-check", 14);
							}
						}
						.frame({.width = 16, .height = 16})
							.background(chosen ? accent : canvas, {.cornerRadius = 4})
							.border(chosen ? bright : muted, {.cornerRadius = 4})
							.padding(6);
					}
					.buttonStyle(Tint{}).help(chosen ? "Deselect order" : "Select order");
					label(count + " owned", 13, muted).width(warning ? 68 : 96);
					if (warning)
					{
						label("!", 16)
							.frame({.width = 28, .height = 28})
							.background({0xff9a3737})
							.help("Order quantity exceeds owned quantity");
					}
				}
				.frame({.width = width, .height = 28}).background({0xff313d59});
				HStack()
				{
					VStack({.spacing = 3})
					{
						thumbnail(picture, 44);
						label(sell ? "WTS" : "WTB", 13)
							.frame({.width = 48, .height = 19})
							.background(canvas, {.cornerRadius = 8});
					}
					.frame({.width = 68, .height = 80}).background(panel);
					VStack()
					{
						HStack()
						{
							counter("market/wfgui-boxes", std::to_string(row.quantity)).width(72);
							counter("warframe/platinum", std::to_string(row.platinum)).width(72);
							label(detail, 13).width(width - 222).help(detail.empty() ? target.name : detail);
						}
						.height(38);
						HStack({.spacing = 2})
						{
							tool(
								"market/wfgui-search", "View listings", [list] { list(); }, 28)
								.allowsHitTesting(!target.slug.empty());
							label((sell ? "Lowest WTS: " : "Highest WTB: ") + price, 13, muted)
								.frame({.width = width - 228, .alignment = Alignment::leading});
							HStack({.spacing = 2})
							{
								tool("market/wfgui-plus", "Add one lot", [w, row] { w->quick_change(row, true); }, 28);
								tool(
									"market/wfgui-pencil", "Edit",
									[w, row, title = target.name] { w->edit(row, Intent::save, title); }, 28);
								tool(
									"market/wfgui-check", "Complete trade",
									[w, row, title = target.name] { w->edit(row, Intent::close, title); }, 28);
								tool(
									"market/wfgui-trash", "Remove",
									[w, row, title = target.name] { w->edit(row, Intent::remove, title); }, 28);
							}
							.allowsHitTesting(editable);
						}
						.height(38);
					}
					.frame({.width = width - 68, .height = 80});
				}
				.width(width);
			}
			.frame({.width = width, .height = 108})
				.background(tile)
				.clipShape(RoundedRectangle{12})
				.border(chosen ? bright : hover, {.cornerRadius = 12});
		}
	};
} // namespace retinue::wfgui::views
