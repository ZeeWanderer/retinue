module;
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:book_p;
import :model;
import :style_p;
import :offer_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OrderBook : View
	{
		Size size;
		ui::ImageResource picture;

		static auto filters(service::ListingInfo const& book, double width)
		{
			auto w = app();
			auto variant = w->variant();
			auto option = [w, variant](std::string title, auto member, unsigned limit)
			{
				auto current = variant.*member;
				auto step = [w, member, limit](bool forward)
				{
					auto next = w->variant();
					auto& value = next.*member;
					if (!value) value = forward ? 0 : limit;
					else if (forward && *value < limit) ++*value;
					else if (!forward && *value > 0) --*value;
					else value.reset();
					w->book_scroll.set(0);
					w->variant.set(next);
				};
				return HStack()
				{
					Button("-", [step] { step(false); }).buttonStyle(Pill{25, false, 25}).help("Previous " + title);
					label(title + ": " + (current ? std::to_string(*current) : "Any"), 13, current ? ink : muted)
						.width(114);
					Button("+", [step] { step(true); }).buttonStyle(Pill{25, false, 25}).help("Next " + title);
				}
				.padding(3).background(canvas, {.cornerRadius = 6});
			};
			auto& limits = book.limits;
			return HFlow({.spacing = 6, .lineSpacing = 4})
			{
				if (limits.rank)
				{
					option("Rank", &service::MarketVariant::rank, *limits.rank);
				}
				if (limits.charges)
				{
					option("Charges", &service::MarketVariant::charges, *limits.charges);
				}
				if (limits.amber_stars)
				{
					option("Amber", &service::MarketVariant::amber_stars, *limits.amber_stars);
				}
				if (limits.cyan_stars)
				{
					option("Cyan", &service::MarketVariant::cyan_stars, *limits.cyan_stars);
				}
				if (!book.subtypes.empty())
				{
					Button("Type: " + (variant.subtype.empty() ? "Any" : variant.subtype),
						[w, values = book.subtypes]
						{
							auto v = w->variant();
							auto it = std::ranges::find(values, v.subtype);
							if (it == values.end()) v.subtype = values.front();
							else v.subtype = ++it == values.end() ? "" : *it;
							w->book_scroll.set(0);
							w->variant.set(std::move(v));
						})
						.buttonStyle(Pill{170, !variant.subtype.empty()});
				}
				if (book.bulk_tradable)
				{
					Button("Per trade: " + std::to_string(w->lot_size()), [w] { w->set_lot(w->lot_size() % 6 + 1); })
						.buttonStyle(Pill{170, w->lot_size() > 1})
						.help("Items in each lot of your order");
				}
			}
			.width(width);
		}

		static auto offers(
			service::PublicBook const& book, std::string const& name, service::OrderSide side, double width)
		{
			auto& rows = side == service::OrderSide::buy ? book.buy : book.sell;
			auto indices = std::views::iota(0u, unsigned(rows.size()));
			// A refresh between press and release must not select a new offer
			// at the old position. The index distinguishes identical offers.
			std::vector<std::string> whispers;
			whispers.reserve(rows.size());
			for (auto& row : rows) whispers.push_back(trade_whisper(row, name, side));
			return ForEach(
				indices, [&whispers](unsigned i) { return std::hash<std::string>{}(whispers[i]) ^ i; },
				[&rows, &whispers, width](unsigned i)
				{ return OfferRow{.width = width, .offer = rows[i], .message = whispers[i]}; });
		}

		auto body() const
		{
			auto w = app();
			auto& feed = w->book();
			auto sale = feed.value;
			auto book = sale ? sale->book : nullptr;
			auto& listing = w->navigation->listing();
			auto item = w->book_item();
			auto name = item && !item->name.empty() ? item->name : listing ? listing->name : std::string{};
			auto slug = sale ? sale->slug : listing ? listing->slug : std::string{};
			auto side = w->book_side();
			bool buyers = side == service::OrderSide::buy;
			auto show = [w](service::OrderSide choice)
			{
				w->set_book_side(choice);
			};
			auto owner = w->account->value;
			bool signedIn = owner && !owner->account.empty();
			bool exact = book && can_list(book->item, w->variant());
			bool ready =
				exact && signedIn && w->account->error.empty() && !w->market_busy() && owner->unresolved.empty();
			auto width = size.width - 10;
			return ScrollView({.limit = size, .track = 5, .fillHeight = true}, w->book_scroll)
			{
				VStack({.spacing = 5})
				{
					HStack({.spacing = 10})
					{
						ZStack()
						{
							if (picture)
							{
								thumbnail(picture, 64);
							}
							else
							{
								icon("ui/market", 34);
							}
						}
						.frame({.width = 64, .height = 64});
						VStack({.spacing = 6, .alignment = HorizontalAlignment::leading})
						{
							Text(name)
								.font(Font{16, 1})
								.foregroundStyle(ink)
								.truncationMode(TruncationMode::tail)
								.frame({.width = width - 74, .alignment = Alignment::leading})
								.help(name);
							HStack({.spacing = 6})
							{
								Button("WTS", [show] { show(service::OrderSide::sell); })
									.buttonStyle(Pill{68, !buyers})
									.help("Sell orders");
								Button("WTB", [show] { show(service::OrderSide::buy); })
									.buttonStyle(Pill{68, buyers})
									.help("Buy orders");
								Spacer();
								tool("ui/refresh", "Refresh listings", [w] { ++w->book_refresh; })
									.allowsHitTesting(!feed.loading);
							}
							.width(width - 74);
						};
					};
					if (item)
					{
						filters(*item, width);
					}
					if (!feed.error.empty())
					{
						label(std::string(feed.error), 13, red).width(width);
					}
					HStack()
					{
						label("Player / Status", 12, muted)
							.frame({.width = width - 148, .alignment = Alignment::leading});
						label("Qty", 12, muted).width(46);
						label("Price", 12, muted).width(86);
					}
					.frame({.width = width, .height = 22});
				}
				.width(size.width);
				VStack({.spacing = 3})
				{
					if (book)
					{
						offers(*book, name, side, width);
						if (buyers ? book->buy.empty() : book->sell.empty())
						{
							label(buyers ? "No buyers" : "No sellers", 14, muted).height(44);
						}
					}
					else if (feed.loading)
					{
						label("Loading listings...", 14, muted).height(44);
					}
				}
				.width(width).padding({.bottom = 10});
				VStack({.spacing = 6})
				{
					if (signedIn && owner->unresolved.empty())
					{
						if (book && !exact)
						{
							label(book->item.item_id.empty() ? "Item unavailable for orders" :
															   "Select a variant to post an order",
								13, muted);
						}
						HStack({.spacing = 10, .alignment = VerticalAlignment::bottom})
						{
							VStack({.spacing = 3, .alignment = HorizontalAlignment::leading})
							{
								label("Platinum", 13, muted);
								number_field(w->post.price_input(), 100, {1, 1000000}).inspectionID<"market.price">();
							};
							VStack({.spacing = 3, .alignment = HorizontalAlignment::leading})
							{
								label("Quantity", 13, muted);
								number_field(w->post.quantity_input(), 100, {w->lot_size(), 1000000, w->lot_size()})
									.inspectionID<"market.quantity">();
							};
							Button(buyers ? "Post buy" : "Post sell", [w, side] { w->start_order(side); })
								.buttonStyle(Pill{width - 220, ready})
								.allowsHitTesting(ready);
						};
					}
					else if (owner)
					{
						Button(signedIn ? "Review orders" : "Sign in to post", [w] { w->select(Page::market); })
							.buttonStyle(Pill{width});
					}
					Button("Open on Warframe.market", [w, slug] { w->open_market(slug); })
						.buttonStyle(Pill{width})
						.allowsHitTesting(service::valid_slug(slug));
				}
				.width(size.width).padding(Edge::vertical, 8);
			};
		}
	};
} // namespace retinue::wfgui::views
