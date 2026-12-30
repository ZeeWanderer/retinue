module;
#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

module retinue.poe2.companion.overlay:wheel_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ShortcutWheel : View
	{
		double width, height;

		static paint::Path sector_dividers(Wheel const& dial)
		{
			paint::Path dividers;
			for (unsigned i = 0; i < dial.sectors(); ++i)
			{
				auto a = dial.angle(i) - std::numbers::pi / dial.sectors();
				auto c = std::cos(a), s = std::sin(a);
				dividers.move(112 + c * 22 - s * .5, 112 + s * 22 + c * .5)
					.line(112 + c * 105 - s * .5, 112 + s * 105 + c * .5)
					.line(112 + c * 105 + s * .5, 112 + s * 105 - c * .5)
					.line(112 + c * 22 + s * .5, 112 + s * 22 - c * .5)
					.close();
			}
			return dividers;
		}

		auto body() const
		{
			auto& dial = *host().model->wheel;
			auto center = dial.center({width, height});
			auto mark = dial.sectors() > 9 ? 32. : 42.;
			VStack()
			{
				ZStack()
				{
					Circle{}
						.fill({0xed11110e})
						.frame({.width = 210, .height = 210})
						.border(edge, {.cornerRadius = 105});
					Circle{}.fill(Color{}).frame({.width = 44, .height = 44}).border(edge, {.cornerRadius = 22});
					Path{sector_dividers(dial)}.fill(edge).frame({.width = 224, .height = 224});
					ZStack(Alignment::topLeading)
					{
						ForEach(dial.slots, byPosition)
						{
							slot, i in
							auto active = dial.selected == i;
							auto angle = dial.angle(i);
							caption(slot.mark, active ? stone : ink, mark == 32 ? 12 : 15, fonts::bold)
								.minimumScaleFactor(.75)
								.frame({.width = mark, .height = mark})
								.clipped()
								.background(active ? pale : Color{}, {.cornerRadius = mark / 2})
								.padding({.top = 112 + 68 * std::sin(angle) - mark / 2,
									.leading = 112 + 68 * std::cos(angle) - mark / 2});
						};
					}
					.frame({.width = 224, .height = 224, .alignment = Alignment::topLeading});
				};
				caption(dial.selected ? dial.slots[*dial.selected].title : "Cancel", pale, 13)
					.minimumScaleFactor(.75)
					.frame({.width = 224, .height = 30})
					.clipped()
					.background(stone);
			}
			.padding({.top = center.y - 112, .leading = center.x - 112}).allowsHitTesting(false);
		}
	};
} // namespace retinue::poe2::companion::views
