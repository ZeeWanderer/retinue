module;
#include <cmath>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:estimate_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :skeleton_p;
import :estimate_factors_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	inline auto reliability(double confidence)
	{
		auto text = confidence >= 90 ? "Very High" :
		            confidence >= 70 ? "High" :
		            confidence >= 50 ? "Moderate" :
		            confidence >= 30 ? "Low" :
		                               "Very Low";
		return caption(text,
			confidence >= 70 ? Color{0xff2fd03b} :
			confidence >= 50 ? pale :
			confidence >= 30 ? Color{0xfffd7907} :
							   Color{0xffe80d0d},
			10);
	}

	struct Estimate : View
	{
		static bool details(Trade const& t)
		{
			return t.expanded_estimate && t.item && !t.estimates.empty();
		}
		static double height(Trade const& t)
		{
			return 64 + (details(t) ? 2 + EstimateFactors::height(t) : 0);
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			bool predictions = !t.estimates.empty();
			auto price = [](double n)
			{
				return amount(std::round(n * 100) / 100);
			};
			return VStack({.spacing = 2})
			{
				Button(perform(&Model::toggle_estimate))
				{
					HStack({.spacing = 4})
					{
						Text("Estimated Value").font({.size = 12, .family = 3}).height(12);
						chevron(t.expanded_estimate).opacity(predictions ? 1. : 0.);
					}
					.padding(2).height(20);
				}
				.buttonStyle(TextAction{}).help("Show or hide price factors").disabled(!predictions);
				if (!predictions)
				{
					pending_lines(
						[](Skeleton bars)
						{
							return VStack({.spacing = 2})
							{
								bars.line(60, 20);
								HStack({.spacing = 4})
								{
									caption("Range:", dim, 10);
									bars.line(40, 12);
									caption("Reliability:", dim, 10);
									bars.line(20, 12);
								}
								.height(12);
							};
						});
				}
				else
				{
					auto& p = t.estimates.front();
					auto icon = windowCurrencies().image(p.currency);
					HStack({.spacing = 4})
					{
						sprite("estimate-approximation", 9, 16);
						caption(price(p.value), ink, 16, 2);
						if (icon)
						{
							Image(icon).scaledToFit().frame({.width = 20, .height = 20});
						}
						else
						{
							caption(p.currency, ink, 14);
						}
					}
					.height(20).help("Estimated asking price; not a guaranteed sale price");
					if (p.low && p.high)
					{
						HStack()
						{
							caption("Range: ", dim, 10);
							caption(price(*p.low) + "-" + price(*p.high) +
										(p.currency == "exalted" ? "ex" : " " + p.currency),
								ink, 10);
							if (p.confidence)
							{
								caption("   Reliability: ", dim, 10);
								reliability(*p.confidence);
							}
						}
						.height(12);
					}
					else
					{
						Spacer().height(12);
					}
				}
				if (details(t))
				{
					EstimateFactors{};
				}
			}
			.frame({.width = 400, .height = height(t)})
				.background({0xff161512}, {.cornerRadius = 4})
				.border({0xff31302a}, {.cornerRadius = 4});
		}
	};
} // namespace retinue::poe2::companion::views
