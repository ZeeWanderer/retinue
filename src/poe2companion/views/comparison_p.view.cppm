module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:comparison_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :item_title_p;
import :item_body_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Comparison : View
	{
		static constexpr double width = 418;
		double height;
		auto body() const
		{
			auto& model = windowState();
			auto index = model.comparison();
			auto& results = model.trade_view.results;
			return Group()
			{
				if (index && results && *index < results->listings.size())
				{
					VStack()
					{
						ItemTitle{.listing = index};
						ItemBody{.rail = false, .listing = index};
					}
					.background(stone)
						.padding(9)
						.background({0xff23221d}, {.cornerRadius = 4})
						.border(edge, {.cornerRadius = 4})
						.frame({.width = width, .height = height, .alignment = Alignment::topLeading})
						.clipped()
						.allowsHitTesting(false);
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
