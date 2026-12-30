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

module retinue.wfgui.app:account_p;
import :model;
import :style_p;
import :order_p;
import :market_toolbar_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Account : View
	{
		Size size;

		static std::string account_notice(Workbench* w)
		{
			std::string notice = w->market_error();
			if (notice.empty()) notice = w->orders.progress();
			if (notice.empty() && !w->order_items->error.empty()) notice = "Item details unavailable";
			if (notice.empty() && !w->presence->error.empty()) notice = w->presence->error;
			return notice;
		}

		auto body() const
		{
			auto w = app();
			auto& feed = w->account();
			auto info = feed.value;
			using Issue = service::MarketAccount::Issue;
			auto can_sign_out = info && (!info->account.empty() || info->issue == Issue::unavailable);
			auto items = w->order_items->value;
			auto busy = w->market_busy();
			auto login = [w]
			{
				auto& current = w->account();
				if (!current.value || !current.value->account.empty() || !current.error.empty() || w->market_busy() ||
					w->email().empty() || w->password().empty())
					return;
				w->update({service::LoginMarket{w->email(), w->password()}});
			};
			auto width = size.width - 24;
			auto cards = w->orders.cards();
			bool review = info && !info->unresolved.empty();
			auto notice = account_notice(w);
			auto status = w->presence->value;
			auto previous = status && info && !info->account.empty() && status->account == info->account &&
			                        w->presence->error.empty() ?
			                    status->previous_mode :
			                    std::nullopt;
			auto decide = [w, status](service::PresenceMode choice)
			{
				if (status && w->presence->value == status && !w->market_busy())
					w->update({service::SetPresence{status->account, status->cursor, choice}});
			};
			auto height = size.height - 164 - (review ? 66 : 0) - (notice.empty() ? 0 : 26) - (previous ? 68 : 0);
			auto grid = GridLayout{.viewport = {size.width - 8, std::max(1., height)},
				.minimum_cell = {370, 108},
				.gap = {8, 8},
				.inset = {.trailing = 6, .bottom = 14, .leading = 8},
				.track = 5,
				.thumb = {0x70ffffff}};
			auto scroll = w->orders.offset.onScrollGeometryChange(&ScrollGeometry::visibleItems,
				[w, cards](std::optional<GridRange> range)
				{
					if (!cards || w->orders.cards() != cards || !range) return;
					std::vector<std::string> ids;
					ids.reserve(range->end - range->first);
					for (auto i = range->first; i < range->end; ++i) ids.push_back((*cards)[i].row.id);
					w->desktop.visible_orders(std::move(ids));
				});
			VStack()
			{
				if (!info || !feed.error.empty() || info->account.empty())
				{
					ScrollView({.limit = size, .track = 6}, w->account_scroll)
					{
						VStack({.spacing = 12})
						{
							label("Warframe.market", 24).padding({.top = 24});
							if (!w->market_error().empty())
							{
								label(w->market_error(), 14, red).multiline().width(340);
							}
							if (!feed.error.empty())
							{
								label(std::string(feed.error), 14, red);
								HStack({.spacing = 10})
								{
									Button("Retry", [w] { w->refresh(); }).buttonStyle(Pill{85}).disabled(busy);
									if (can_sign_out)
									{
										Button(
											"Sign out", [w, info] { w->update({service::LogoutMarket{info->cursor}}); })
											.buttonStyle(Pill{95})
											.disabled(busy)
											.inspectionID<"market.localSignOut">();
									}
								};
							}
							else if (!info)
							{
								label("Checking account...", 16, muted);
							}
							else if (info->account.empty())
							{
								if (info->issue == Issue::expired)
								{
									label("Session expired. Sign in again.", 15, gold);
								}
								else if (info->issue == Issue::unverified)
								{
									label("Verify your account on Warframe.market before signing in.", 15, gold)
										.multiline()
										.width(312);
								}
								else
								{
									label("Sign in to manage your orders", 15, muted).padding({.bottom = 8});
								}
								label("Email", 14, muted).frame({.width = 312, .alignment = Alignment::leading});
								field(w->email.binding(), 312);
								label("Password", 14, muted).frame({.width = 312, .alignment = Alignment::leading});
								SecureField(w->password.binding(), {.size = 15})
									.frame({.width = 296, .height = 30, .alignment = Alignment::leading})
									.padding(Edge::horizontal, 8)
									.background(canvas, {.cornerRadius = 5})
									.border(hover, {.cornerRadius = 5})
									.onSubmit(login);
								Button(busy ? "Signing in..." : "Sign in", login)
									.buttonStyle(Pill{150, true})
									.allowsHitTesting(!busy && !w->email().empty() && !w->password().empty());
								Button("Browse public listings",
									[w]
									{
										w->navigate([](Navigation& n) { n.show(Rail::market); });
										w->lookup.find();
									})
									.buttonStyle(Pill{210});
							}
						}
						.frame({.width = width}).padding({.top = 14});
					};
				}
				else if (cards)
				{
					MarketToolbar{.width = width}.padding({.top = 10, .bottom = 10});
					if (previous)
					{
						VStack({.spacing = 5})
						{
							label(std::format("Previous visibility: {}",
									  order_choices(OrderField::presence)[unsigned(*previous)]),
								14, gold)
								.width(width);
							HStack({.spacing = 8})
							{
								if (*previous != service::PresenceMode::invisible)
								{
									Button("Use for this account", [decide, prior = *previous] { decide(prior); })
										.buttonStyle(Pill{170, true});
								}
								Button("Keep invisible", [decide] { decide(service::PresenceMode::invisible); })
									.buttonStyle(Pill{146});
							};
						}
						.height(68).allowsHitTesting(!busy);
					}
					if (review)
					{
						VStack({.spacing = 5})
						{
							label("An order change was interrupted. Check the current orders.", 14, gold).width(width);
							Button("I reviewed the orders",
								[w, info]
								{
									w->update(
										{service::ReviewOrderChange{{info->account, info->unresolved}, info->cursor}});
								})
								.buttonStyle(Pill{205, true})
								.allowsHitTesting(!busy);
						}
						.height(66);
					}
					if (!notice.empty())
					{
						label(notice, 14, w->orders.progress().empty() ? red : gold)
							.frame({.width = width, .height = 26})
							.help(notice);
					}
					ZStack()
					{
						LazyVGrid(grid, scroll, cards, \.key,
							[w, items, enabled = !review && !busy](OrderCard const& card, Size cell)
							{
								auto picture = ui::ImageResource{};
								if (items)
								{
									if (auto it = items->find(card.row.item); it != items->end())
										picture = w->image(it->second.item.image);
								}
								return OrderRow{
									.card = card, .picture = picture, .width = cell.width, .editable = enabled};
							});
						if (cards->empty())
						{
							label(info->orders.empty() ? "No orders" : "No matching orders", 16, muted);
						}
					}
					.frame({.width = grid.viewport.width, .height = grid.viewport.height});
				}
			}
			.frame({.width = size.width, .height = size.height, .alignment = Alignment::top});
		}
	};
} // namespace retinue::wfgui::views
