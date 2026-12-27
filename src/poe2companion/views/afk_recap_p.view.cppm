module;
#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:afk_recap_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct AfkRecap : View
	{
		Panel panel;
		double width;

		static auto column(std::string heading, Hud::Rows const& entries, double extent)
		{
			auto amount = extent * .36;
			return VStack({.spacing = 3})
			{
				section(std::move(heading), extent, gold, 15);
				rule(extent);
				rows(entries,
					[=](auto& row, unsigned)
					{
						return HStack({.spacing = 8})
						{
							caption(row.first, dim, 13)
								.minimumScaleFactor(.88)
								.truncationMode(TruncationMode::tail)
								.frame({.width = extent - amount - 8, .height = 21, .alignment = Alignment::leading})
								.clipped();
							caption(row.second, ink, 13)
								.minimumScaleFactor(.84)
								.truncationMode(TruncationMode::tail)
								.frame({.width = amount, .height = 21, .alignment = Alignment::trailing})
								.clipped();
						};
					});
				if (entries.empty())
				{
					section("No entries yet", extent, dim);
				}
			};
		}

		static auto trades(Model const& m, double extent, bool compact)
		{
			auto& ledger = m.ledger;
			Hud::Rows amounts, history;
			amounts.emplace_back("Trades valued", std::format("{} / {}", ledger.valued, ledger.count));
			if (ledger.valued)
			{
				amounts.emplace_back("Sales", std::format("{:.2f}", ledger.earned));
				amounts.emplace_back("Purchases", std::format("{:.2f}", ledger.spent));
				amounts.emplace_back("Net", std::format("{:+.2f}", ledger.earned - ledger.spent));
			}
			auto recent = m.session_trades();
			for (auto it = recent.rbegin(); it != recent.rend() && history.size() < (compact ? 4u : 8u); ++it)
			{
				auto& offer = it->offer;
				history.emplace_back(
					(it->outgoing() ? "Bought: " : "Sold: ") + offer.item, offer.price.empty() ? "-" : offer.price);
			}
			return HStack({.spacing = 24, .alignment = VerticalAlignment::top})
			{
				column(std::format("Trade totals ({})", ledger.unit()), amounts, extent);
				column("Recent trades", history, extent);
			};
		}

		auto body() const
		{
			auto& m = host().model();
			auto& report = host().banner().report;
			bool compact = panel == Panel::recap_mini;
			auto extent = (width - 60) / 2;
			auto height = std::min(currentWindow().available.height, compact ? 310. : 584.);
			return Group()
			{
				if (report && report->panel == panel)
				{
					ScrollView({{width, height}, 6, brass}, m.report_scroll)
					{
						VStack()
						{
							ZStack(Alignment::trailing)
							{
								caption("PoE2 - Session Recap", ink, 13)
									.frame({.width = width, .height = 30})
									.background({0xff171512})
									.gesture(host().drag(panel));
								HStack({.spacing = 6})
								{
									Button(compact ? "Full" : "Mini", perform(&Model::swap_recap, panel))
										.buttonStyle(PanelButton{60, gold})
										.help(compact ? "Swap to full mode" : "Swap to mini mode (closes on return)");
									closeButton(perform(&Model::close_recap, panel));
								};
							};
							rule(width);
						};
						VStack({.spacing = 16})
						{
							if (!compact && !host().banner().area_context.empty())
							{
								caption(host().banner().area_context, ink, 13)
									.minimumScaleFactor(.85)
									.width(width - 36)
									.clipped();
							}
							if (!report->trade_page)
							{
								HStack({.spacing = 24, .alignment = VerticalAlignment::top})
								{
									column("Current session", report->summary, extent);
									column("Recent areas", report->areas, extent);
								};
							}
							if (report->trade_page || (!compact && !m.session_trades().empty()))
							{
								trades(m, extent, compact);
							}
						}
						.padding({.top = 10, .bottom = 12, .leading = 15})
							.frame({.height = compact ? std::optional{height - 57} : std::nullopt,
								.alignment = Alignment::topLeading});
						if (compact)
						{
							caption(report->closing ? std::format("Session will close in {}s", report->closing) :
									m.session_trades().empty() ? "" :
									report->trade_page         ? "2 / 2" :
																 "1 / 2",
								report->closing ? gold : dim)
								.frame({.width = width, .height = 26})
								.background({0xff1c1a15});
						}
					}
					.background(stone).border(edge).blocksPointerEvents();
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
