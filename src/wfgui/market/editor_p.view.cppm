module;
#include <algorithm>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:editor_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Editor : View
	{
		static auto number(std::string title, Binding<std::string> value, IntegerSteps steps)
		{
			return VStack({.spacing = 4, .alignment = HorizontalAlignment::leading})
			{
				label(title, 13, muted);
				number_field(value, 154, steps);
			};
		}

		auto body() const
		{
			auto w = app();
			auto& d = w->draft();
			auto detail = order_detail(d.order);
			auto title = d.intent == Intent::close               ? "Complete trade" :
			             d.intent == Intent::remove              ? "Remove order" :
			             !d.order.id.empty()                     ? "Update order" :
			             d.order.side == service::OrderSide::buy ? "Buy order" :
			                                                       "Sell order";
			auto item = d.intent == Intent::save && d.item ? &*d.item : nullptr;
			auto limits = d.limits();
			std::string quantity = "Quantity";
			if (d.intent == Intent::save)
			{
				if (auto terms = d.checked(); terms && std::to_string(terms->quantity) != d.quantity)
					quantity += " (lists " + std::to_string(terms->quantity) + ")";
			}
			double height = w->screen->height / w->screen->scale - 68;
			return ScrollView({.limit = {340, height}, .track = 5}, w->order_edit_scroll)
			{
				VStack({.spacing = 6})
				{
					label(title, 20);
					label(d.title, 16, gold).multiline().width(310);
					if (!detail.empty())
					{
						label(detail, 14, muted).multiline().width(310);
					}
				}
				.padding({.bottom = 14});
				VStack({.spacing = 12})
				{
					if (d.intent != Intent::save)
					{
						HStack({.spacing = 8})
						{
							label(d.order.side == service::OrderSide::sell ? "Sell" : "Buy", 14);
							label(std::to_string(d.order.quantity) + " available", 14, muted);
							counter("warframe/platinum", std::to_string(d.order.platinum));
						};
					}
					if (d.intent != Intent::remove)
					{
						HFlow({.spacing = 12, .lineSpacing = 10})
						{
							if (d.intent == Intent::save)
							{
								number("Platinum", w->draft.binding<&OrderDraft::price>(), {1, 1000000});
							}
							number(quantity, w->draft.binding<&OrderDraft::quantity>(), d.quantity_steps());
							if (limits.rank)
							{
								number("Rank", w->draft.binding<&OrderDraft::rank>(), {0, *limits.rank});
							}
							if (limits.charges)
							{
								number("Charges", w->draft.binding<&OrderDraft::charges>(), {0, *limits.charges});
							}
							if (limits.amber_stars)
							{
								number("Amber stars", w->draft.binding<&OrderDraft::amber>(), {0, *limits.amber_stars});
							}
							if (limits.cyan_stars)
							{
								number("Cyan stars", w->draft.binding<&OrderDraft::cyan>(), {0, *limits.cyan_stars});
							}
							if (d.lot_editable())
							{
								number("Per trade", w->draft.binding<&OrderDraft::lot>(), {1, 6});
							}
						}
						.width(320);
					}
					if (item && !item->subtypes.empty())
					{
						Button("Type: " + d.subtype,
							[w]
							{
								w->draft.update(
									[](OrderDraft& d)
									{
										auto& types = d.item->subtypes;
										auto it = std::ranges::find(types, d.subtype);
										if (it == types.end() || ++it == types.end()) d.subtype = types.front();
										else d.subtype = *it;
										return true;
									});
							})
							.buttonStyle(Pill{242, true});
					}
					if (d.intent == Intent::save)
					{
						Button(d.visible ? "Visible" : "Hidden",
							[w]
							{
								w->draft.update(
									[](OrderDraft& value)
									{
										value.visible = !value.visible;
										return true;
									});
							})
							.buttonStyle(Pill{103, d.visible});
					}
				}
				.width(335);
				VStack({.spacing = 10})
				{
					if (!w->validation().empty())
					{
						label(w->validation(), 14, red).multiline().width(310);
					}
					HStack({.spacing = 8})
					{
						Button("Cancel", [w] { w->navigate([](Navigation& n) { n.escape(); }); })
							.buttonStyle(Pill{116});
						Button("Confirm", [w] { w->submit(); }).buttonStyle(Pill{116, true});
					};
				}
				.padding({.top = 14});
			}
			.padding(20)
				.background(panel, {.cornerRadius = 10})
				.border(hover, {.cornerRadius = 10})
				.inspectionID<"market.editor">()
				.blocksPointerEvents();
		}
	};
} // namespace retinue::wfgui::views
