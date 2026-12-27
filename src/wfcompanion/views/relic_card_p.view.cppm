module;
#include <string>
#include <utility>

module retinue.wf.overlay:relic_card_p;
import :model;
import :style_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct RelicCard : View
	{
		Suggestion item;
		bool operator==(RelicCard const&) const = default;

		auto body() const
		{
			return VStack({.spacing = 5})
			{
				HStack({.spacing = 8})
				{
					if (item.vaulted)
					{
						icon(Icon::vaulted, 24);
					}
					Text(item.owned).font(17);
					Text(item.name).font(19);
				}
				.frame({.width = 220, .height = 24}).clipped();
				HStack({.spacing = 10})
				{
					Text("E. profits:").font(17);
					balance(Icon::platinum, item.platinum, 17);
					balance(Icon::ducats, item.ducats, 17);
				};
			}
			.frame({.width = 230.5, .height = 63})
				.background({0xff20283e}, {.cornerRadius = 15})
				.border(item.favorite ? Color{0xd6fcff45} : Color{0}, {.width = 2, .cornerRadius = 15});
		}
	};
} // namespace retinue::wf::views
