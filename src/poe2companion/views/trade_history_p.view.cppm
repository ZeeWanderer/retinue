module;
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:trade_history_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct TradeHistory : View
	{
		bool session_only{};

		auto body() const
		{
			auto& m = host().model();
			auto& ledger = m.ledger;
			auto recent = m.session_trades();
			auto entries = session_only ? recent : std::span<InboxEntry const>(m.completed);
			auto earlier = entries.first(entries.size() - recent.size());
			VStack({.spacing = 4})
			{
				HStack()
				{
					section(std::format("Session: {} / {} trades valued", ledger.valued, ledger.count), 260, ink);
					Button(std::string(ledger.unit()) + (ledger.pending() ? " ..." : ""), perform(&Model::quote))
						.buttonStyle(PanelButton{128, gold});
				};
				if (ledger.valued)
				{
					auto net = ledger.earned - ledger.spent;
					Text::formatted("Sales {:.2f}     Purchases {:.2f}     Net ", ledger.earned, ledger.spent)
						.appending(std::format("{:+.2f}", net), net < 0 ? warning :
																net > 0 ? selected :
																		  ink)
						.font(fonts::regular(13))
						.foregroundStyle(ink);
				}
				if (!ledger.league.empty())
				{
					caption(ledger.league, dim);
				}
				ForEach(entries | std::views::reverse)
				{
					entry in
					VStack()
					{
						if (!earlier.empty() && entry.id == earlier.back().id)
						{
							section("Earlier trades", 380, dim);
						};
						HStack({.spacing = 8})
						{
							VStack()
							{
								section(entry.offer.item, 298, ink, 13);
								section((entry.outgoing() ? "Buy   " : "Sale   ") + entry.offer.price + "   " +
											entry.offer.player,
									298, entry.outgoing() ? pale : selected);
							};
							Button(entry.outgoing() ? "Leave" : "Kick", perform(&Model::copy_party, entry.id))
								.buttonStyle(PanelButton{80});
						};
					};
				};
				if (!session_only && (!entries.empty() || !m.dismissed.empty()))
				{
					ForEach(m.dismissed)
					{
						row in
						section("Dismissed: " + row.offer.player + "   " + row.offer.item, 380);
					};
					Button("Clear history", perform(&Model::clear_history)).buttonStyle(PanelButton{128});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
