module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:review_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OrderReviewPanel : View
	{
		std::shared_ptr<OrderReview const> plan;
		auto body() const
		{
			auto w = app();
			auto rows = std::views::iota(0u, unsigned(plan->details.size()));
			return ScrollView(
				{.limit = {388, w->screen->height / w->screen->scale - 76}, .track = 5}, w->order_edit_scroll)
			{
				VStack({.spacing = 6})
				{
					label(plan->title + "?", 20);
					label(std::to_string(plan->details.size()) + " affected", 14, gold);
				}
				.padding({.bottom = 12});
				VStack({.spacing = 8})
				{
					ForEach(
						rows, [](unsigned i) { return i; },
						[p = plan](unsigned i) { return label(p->details[i], 14).multiline().width(372); });
				};
				VStack({.spacing = 8})
				{
					if (!w->validation().empty())
					{
						label(w->validation(), 14, red).multiline().width(360);
					}
					HStack({.spacing = 8})
					{
						Button("Cancel", [w] { w->navigate([](Navigation& n) { n.escape(); }); })
							.buttonStyle(Pill{116});
						Button("Confirm", [w] { w->confirm_orders(); }).buttonStyle(Pill{116, true});
					};
				}
				.padding({.top = 12});
			}
			.padding(20)
				.background(panel, {.cornerRadius = 10})
				.border(hover, {.cornerRadius = 10})
				.blocksPointerEvents();
		}
	};
} // namespace retinue::wfgui::views
