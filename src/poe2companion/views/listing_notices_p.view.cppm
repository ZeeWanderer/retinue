module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:listing_notices_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ListingNotices : View
	{
		static auto notice(ListingNotice const& line)
		{
			return HStack({.spacing = 8})
			{
				Rectangle{}.fill(line.color.empty() ? brass : marker(line.color)).frame({.width = 3, .height = 24});
				caption(std::format("{} \u00d7 {} newly listed", line.count, line.name), pale, 13)
					.minimumScaleFactor(.85)
					.frame({.width = 245, .height = 24, .alignment = Alignment::leading})
					.clipped();
			}
			.padding(3).background(paper, {.cornerRadius = 3}).border(edge, {.cornerRadius = 3});
		}

		auto body() const
		{
			auto& lines = host().notices();
			return VStack({.spacing = 4})
			{
				rows(lines, [&](auto&, unsigned i) { return notice(lines[lines.size() - 1 - i]); });
			}
			.allowsHitTesting(false);
		}
	};
} // namespace retinue::poe2::companion::views
