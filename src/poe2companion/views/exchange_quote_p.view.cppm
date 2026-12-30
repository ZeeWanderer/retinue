module;
#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:exchange_quote_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :skeleton_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ExchangeQuote : View
	{
		static constexpr double height = 48;

		static auto content(Trade const& t)
		{
			auto& price = t.prices.front();
			auto icon = windowCurrencies().image(price.currency);
			auto count = t.draft.stock.min.value_or(1.);
			auto quantity = count * price.value < 1 ? 1. / price.value : count;
			auto& times = price.timestamps;
			auto& values = price.history;
			bool trend = values.size() >= 2 && values.size() == times.size() && times.back() > times.front() &&
			             std::ranges::is_sorted(times) &&
			             std::ranges::all_of(values, [](double v) { return v > 0 && std::isfinite(v); });
			paint::Path line;
			double change{};
			if (trend)
			{
				auto [low, high] = std::ranges::minmax(values);
				for (unsigned i = 0; i < times.size(); ++i)
				{
					auto x = 76. * (times[i] - times.front()) / (times.back() - times.front());
					auto y = low == high ? 7.5 : 15. * (high - values[i]) / (high - low);
					if (!i) line.move(x, y);
					else line.line(x, y);
				}
				change = (values.back() / values.front() - 1.) * 100;
			}
			return HStack()
			{
				VStack({.spacing = 1})
				{
					HStack()
					{
						caption(amount(quantity), ink, 16, fonts::bold);
						exchange_mark();
						caption(amount(quantity * price.value), ink, 16, fonts::bold);
						if (icon)
						{
							Image(icon).scaledToFit().frame({.width = 21, .height = 21}).help(price.currency);
						}
						else
						{
							caption(" " + price.currency, ink);
						}
					};
					if (quantity == count && count > 1)
					{
						caption(amount(count) + " \u00d7 " + amount(price.value), dim, 11);
					}
				}
				.width(trend || t.stale ? 200. : 400.);
				if (trend)
				{
					VStack({.spacing = 4})
					{
						HStack({.spacing = 8})
						{
							Path{std::move(line)}.stroke(dim, 1.5).frame({.width = 76, .height = 15});
							caption(std::format("{:+.0f}%", change), std::abs(change) < .1 ? dim :
																	 change > 0            ? selected :
																							 warning);
						};
						caption(t.stale ? "last 7 days (cached)" : "last 7 days", dim, 11);
					}
					.width(200);
				}
				else if (t.stale)
				{
					caption("Cached price").width(200);
				}
			}
			.help("Exchange history over the last 7 days");
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			VStack()
			{
				if (t.busy(Interest::prices))
				{
					pending_lines(
						[](Skeleton bars)
						{
							return HStack()
							{
								bars.line(96, 20).width(200);
								bars.line(76, 16).width(200);
							};
						});
				}
				else
				{
					content(t);
				}
			}
			.frame({.width = 400, .height = height})
				.background({0xff161512}, {.cornerRadius = 4})
				.border({0xff31302a}, {.cornerRadius = 4});
		}
	};
} // namespace retinue::poe2::companion::views
