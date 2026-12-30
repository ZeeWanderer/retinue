module;
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>

module retinue.poe2.companion.overlay:action_feedback_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ActionFeedback : View
	{
		double width, height;
		Rect avoid{};
		auto body() const
		{
			auto& feedback = host().model().feedback;
			auto limit = std::min(480., width - 8);
			auto top = 44.;
			bool overlaps = avoid.x < (width + limit) / 2 && avoid.x + avoid.width > (width - limit) / 2 &&
			                avoid.y < top + 31 && avoid.y + avoid.height > top;
			Group()
			{
				if (feedback)
				{
					caption(feedback->message, pale, 13)
						.height(31)
						.padding(Edge::horizontal, 16)
						.background({0xe811110e}, {.cornerRadius = 3})
						.width(limit)
						.clipped()
						.width(width)
						.padding(Edge::top, overlaps ? std::min(height - 31, avoid.y + avoid.height + 8) : top);
				}
			}
			.animation({std::chrono::milliseconds(180), Curve::ease_in_out}, feedback.has_value())
				.allowsHitTesting(false);
		}
	};
} // namespace retinue::poe2::companion::views
