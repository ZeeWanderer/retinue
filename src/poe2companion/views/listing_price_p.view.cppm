module;
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.poe2.companion.overlay:listing_price_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ListingPrice : View
	{
		std::string number, currency;
		std::optional<Equivalent> equivalent;
		double width;
		bool ratio;

		static std::string tier(std::string_view id)
		{
			auto greater = id.starts_with("greater-");
			if (!greater && !id.starts_with("perfect-")) return {};
			id.remove_prefix(8);
			if (id == "orb-of-transmutation" || id == "orb-of-augmentation" || id == "regal-orb" ||
				id == "exalted-orb" || id == "chaos-orb")
				return greater ? "II" : "III";
			return {};
		}
		std::string price_hint(CurrencyArt const& art) const
		{
			auto hint = art.label(currency);
			if (!equivalent) return hint;
			auto value = equivalent->amount;
			auto price = value < .01 ? "<0.01" : "\u2248 " + amount(std::round(value * 100) / 100);
			return price + " " + art.label(equivalent->currency);
		}
		std::string currency_label() const
		{
			auto label = currency;
			std::ranges::replace(label, '_', ' ');
			return label;
		}
		auto body() const
		{
			auto& art = windowCurrencies();
			auto icon = art.image(currency);
			auto hint = price_hint(art);
			auto amount = number + (ratio ? "" : " \u00d7");
			Group()
			{
				if (icon)
				{
					HStack({.spacing = 3})
					{
						caption(amount, ink, 12, fonts::bold);
						ZStack(Alignment::bottomTrailing)
						{
							Image(icon).scaledToFit().frame({.width = 20, .height = 20});
							auto suffix = tier(currency);
							if (!suffix.empty())
							{
								caption(suffix, ink, 8, fonts::bold).background({0xcc000000});
							}
						};
					};
				}
				else
				{
					caption(amount + " " + currency_label(), ink, 12, fonts::bold).minimumScaleFactor(.8);
				}
			}
			.frame({.width = width, .height = 31}).clipped().help(hint);
		}
	};
} // namespace retinue::poe2::companion::views
