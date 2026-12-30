module;
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:exchange_row_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :listing_price_p;
import :listing_row_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ExchangeRow : View
	{
		ExchangeLine line;
		static constexpr double height = 56;

		static std::string totalCost(Trade const& t, unsigned seller)
		{
			std::string text;
			for (auto& cost : t.book.costs(t.results->listings[seller], seller))
			{
				if (!text.empty()) text += " + ";
				text += amount(cost.amount) + " " + windowCurrencies().label(cost.currency);
			}
			return text;
		}

		static auto side(double total, std::string const& currency, double rate, std::string const& other)
		{
			return VStack()
			{
				ListingPrice{
					.number = amount(total), .currency = currency, .equivalent = {}, .width = 112, .ratio = false};
				caption(std::format("1 \u2248 {:.4g} {}", rate, other), dim, 11)
					.minimumScaleFactor(.8)
					.width(112)
					.clipped();
			};
		}

		static auto step(ListingActions act, unsigned index, LotChange change, std::string title, bool enabled)
		{
			return Button(act(&Model::adjust_lots, index, change))
			{
				caption(std::move(title), enabled ? ink : dim)
					.minimumScaleFactor(.8)
					.frame({.width = 40, .height = 23})
					.clipped();
			}
			.buttonStyle(RowButton{Color{0xff22201a}}).disabled(!enabled);
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			auto& row = t.results->listings[line.seller];
			auto& seller = t.book.sellers[line.seller];
			ListingActions act{line.seller};
			VStack()
			{
				if (line.heading)
				{
					auto total = totalCost(t, line.seller);
					auto text = t.book.whisper(row, line.seller);
					HStack()
					{
						Button(act(&Model::fold_seller))
						{
							HStack()
							{
								chevron(!seller.collapsed).width(26);
								VStack({.spacing = 2, .alignment = HorizontalAlignment::leading})
								{
									caption(row.account, ink, 13, fonts::bold);
									caption(total, pale)
										.minimumScaleFactor(.8)
										.frame({.width = 218, .alignment = Alignment::leading})
										.clipped();
								}
								.frame({.width = 218, .alignment = Alignment::leading}).clipped();
							}
							.frame({.width = 244, .height = 55});
						}
						.buttonStyle(RowButton{}).help(total);
						listed(row.indexed_ms, 70);
						if (!text.empty())
						{
							Button("Copy", act(&Model::copy_whisper)).buttonStyle(PanelButton{68}).width(80).help(text);
						}
						else
						{
							Spacer().width(80);
						}
					}
					.background({0xff23211b});
				}
				else
				{
					auto& offer = row.offers[line.offer];
					auto lots = seller.lots[line.offer];
					auto maximum = static_cast<unsigned>(offer.stock / offer.lot);
					HStack()
					{
						side(offer.amount * lots, offer.pay, offer.lot / offer.amount, offer.receive);
						exchange_mark(18);
						side(offer.lot * lots, offer.receive, offer.amount / offer.lot, offer.pay);
						VStack({.spacing = 3})
						{
							caption(std::to_string(offer.stock), ink);
							caption(lots == 1 ? "1 lot" : std::format("{} lots", lots), dim, 11);
						}
						.width(64);
						VStack({.spacing = 2})
						{
							HStack({.spacing = 2})
							{
								step(act, line.offer, LotChange::less, "-", lots > 1);
								step(act, line.offer, LotChange::more, "+", lots < maximum);
							};
							HStack({.spacing = 2})
							{
								step(act, line.offer, LotChange::minimum, "1", lots > 1);
								step(act, line.offer, LotChange::maximum, std::to_string(maximum), lots < maximum);
							};
						}
						.width(88);
					}
					.frame({.width = listing_width, .height = 55});
				}
				Rectangle{}.fill({0xff302e27}).frame({.width = listing_width, .height = 1});
			};
		}
	};
} // namespace retinue::poe2::companion::views
