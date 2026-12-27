module;
#include <chrono>
#include <cmath>
#include <numbers>

module retinue.poe2.companion.overlay:skeleton_p;
import retinue.poe2.companion.presentation;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	// Keep text slots at their real line heights. One clock drives the pending
	// group, not each bar, and a quick response never wakes it.
	struct Skeleton
	{
		double alpha;

		auto line(double width, double height) const
		{
			return RoundedRectangle{.cornerRadius = 3}
			    .fill({0x21e0dbce})
			    .frame({.width = width, .height = height * .6})
			    .opacity(alpha)
			    .height(height);
		}
	};

	inline auto pending_lines(auto content)
	{
		using namespace std::chrono_literals;
		return TimelineView(AnimationSchedule{33ms, 500ms}, [content](auto elapsed)
			{ return content(Skeleton{.7 + .3 * std::cos(elapsed.count() * std::numbers::pi)}); })
		    .allowsHitTesting(false);
	}
} // namespace retinue::poe2::companion::views
