module;
#include <cmath>
#include <string>
#include <utility>

module retinue.wf.overlay:tooltip_p;
import :model;
import :style_p;

namespace retinue::wf::views
{
	using namespace ui;

	inline bool fits(PriceTag const& tag, Viewport view)
	{
		auto& h = tag.hover;
		if (!(h.scale >= .25 && h.scale <= 8) || std::lround(view.width * view.scale) != h.width ||
			std::lround(view.height * view.scale) != h.height)
			return false;
		return h.price[2] > 0 && h.price[1] >= 0 && h.price[3] > h.price[1] && h.price[3] <= h.height &&
		       h.panel[2] <= h.width && h.panel[2] - h.price[2] >= 98 * h.scale;
	}

	struct Tooltip : View
	{
		PriceTag tag;
		Viewport viewport;

		auto body() const
		{
			auto& hover = tag.hover;
			auto fit = hover.scale / viewport.scale;
			auto x = hover.price[2] / viewport.scale;
			auto y = hover.price[1] / viewport.scale;
			auto h = (hover.price[3] - hover.price[1]) / hover.scale;
			auto w = (hover.panel[2] - hover.price[2]) / hover.scale - 48;
			auto badges = tag.parent.value_or(Badges{});
			return HStack({.spacing = 6})
			{
				if (tag.loading || tag.platinum)
				{
					HStack({.spacing = 6})
					{
						icon(Icon::platinum, 18);
						Text(tag.platinum ? std::to_string(*tag.platinum) : "...")
							.font(19)
							.foregroundStyle({0xffc3aa5d});
					}
					.padding({.trailing = 6});
				}
				if (badges.owned)
				{
					icon(Icon::owned, 14).frame({.width = 18, .height = 18});
				}
				if (badges.mastered)
				{
					icon(Icon::mastered, 18);
				}
				if (badges.subsumed)
				{
					icon(Icon::subsumed, 18);
				}
			}
			.frame({.width = w, .height = h, .alignment = Alignment::leading})
				.clipped()
				.padding(Edge::leading, 8)
				.layoutScale(fit)
				.padding({.top = y, .leading = x});
		}
	};
} // namespace retinue::wf::views
