module;
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:card_overlay_p;
import :model;
import :style_p;
import :card_face_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct CardOverlay : View
	{
		Size area;
		auto body() const
		{
			auto w = app();
			return HoverPreview(w->card, {std::chrono::milliseconds(180), Curve::ease_out},
				{std::chrono::milliseconds(140), Curve::ease_in_out},
				[w, area = area](HoverState<CardTarget>::Active const& hit, double amount)
				{
					auto card = hit.value;
					card.mod = w->planner.decorate(card.mod);
					auto width = card.width * (1 + .1 * amount);
					width = std::min({width, area.width, area.height});
					if (!card.art && !card.mod.image.empty()) card.art = w->image(card.mod.image);
					Point center{hit.anchor.x + hit.anchor.width * .5, hit.anchor.y + hit.anchor.height * .5};
					return CardFace{.target = card, .width = width, .amount = amount, .available = area.height - 8}
					    .hoverContent(hit)
					    .inspectionID<"build.preview">()
					    .position(center, area);
				});
		}
	};
} // namespace retinue::wfgui::views
