module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.wf.overlay:relics_view_p;
import :model;
import :style_p;
import :suggestions_p;
import :rewards_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct RelicsView : View
	{
		Overlay model;
		Viewport viewport;
		bool operator==(RelicsView const&) const = default;

		auto body() const
		{
			auto& panel = model.relic();
			auto width = double(viewport.width);
			auto height = double(viewport.height);
			bool list = panel && panel->kind == RelicPanel::Kind::suggestions;
			auto scale = std::min({1., width / 510., height / 250.});
			// The game spreads choices with screen height. Keep typography and the
			// card rows at their logical size until there is too little room.
			auto band = std::min(width, 1000. * height / 1080.);
			auto row = std::min({1., band / 950., (height * 450 / 1080.) / 340.});
			auto inner = band / row - 14;
			return ZStack(Alignment::topLeading)
			{
				if (list)
				{
					Suggestions{.data = panel, .model = model}.layoutScale(scale).frame(
						{.width = width, .height = height, .alignment = Alignment::topTrailing});
				}
				else if (panel)
				{
					Rewards{.data = panel, .inner = inner, .interactiveSource = model.interactive.binding()}
						.layoutScale(row)
						.padding(Edge::top, height * 630. / 1080. + 15 * row)
						.frame({.width = width, .height = height, .alignment = Alignment::top});
				}
			};
		}
	};
} // namespace retinue::wf::views
