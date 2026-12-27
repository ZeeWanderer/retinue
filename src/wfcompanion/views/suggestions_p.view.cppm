module;
#include <memory>
#include <string>
#include <utility>

module retinue.wf.overlay:suggestions_p;
import :model;
import :style_p;
import :relic_card_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct Suggestions : View
	{
		Panel data;
		Overlay model;
		bool operator==(Suggestions const&) const = default;

		auto header() const
		{
			constexpr Color heading{0xff20283e};
			return ZStack()
			{
				Rectangle{}
					.fill(heading)
					.frame({.width = 476, .height = 22})
					.frame({.width = 476, .height = 44, .alignment = Alignment::bottom});
				Text("Recommended relics").font(21);
				HStack({.spacing = 3})
				{
					icon(Icon::traces, 24);
					Text(data->traces).font(16);
					Spacer();
					Button([model = model] { model.dismiss(); })
					{
						icon(Icon::close, 20).padding(6);
					};
				}
				.frame({.width = 456, .height = 44}).padding({.leading = 8});
			}
			.frame({.width = 476, .height = 44}).background(heading, {.cornerRadius = 18});
		}

		auto body() const
		{
			GridLayout grid{.viewport = {476, 141},
				.minimum_cell = {230, 63},
				.gap = {5, 5},
				.inset = {5, 2, 5, 5},
				.track = 3,
				.thumb = {0x70ffffff},
				.indicator = {.topShadow = {0x30000006}, .bottomShadow = {0x30000006}}};
			return VStack()
			{
				header();
				ZStack()
				{
					LazyVGrid(grid, model.scroll, data->suggestions, &Suggestion::key,
						[](Suggestion const& row) { return RelicCard{.item = row}; });
					if (data->suggestions->empty())
					{
						Text("No owned relics found for this era").font(16);
					}
				}
				.background({0xff101623});
				instructions(model.interactive()).font(16).frame({.width = 476, .height = 31});
			}
			.padding(2)
				.background({0xff171e30}, {.cornerRadius = 20})
				.border({0xffacafb4}, {.width = 2, .cornerRadius = 20})
				.blocksPointerEvents()
				.padding({.top = 20, .trailing = 20});
		}
	};
} // namespace retinue::wf::views
