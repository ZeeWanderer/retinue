module;
#include <algorithm>
#include <chrono>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:usage_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	inline std::string trade_notice(std::string const& status)
	{
		if (status == "invalid_item") return "Item text not recognized";
		if (status == "not_in_trade_catalog") return "Item not found in the trade catalog";
		if (status == "unknown_currency") return "Currency not found in the exchange catalog";
		if (status == "unidentified_unique") return "Could not identify the unique item";
		if (status == "invalid_link") return "Invalid trade link";
		if (status == "different_league") return "This trade link is for a different league";
		if (status == "share_too_large") return "Too many searches to share at once";
		if (status == "invalid_share") return "Invalid shared search";
		if (status == "invalid_section") return "Unknown trade category";
		if (status == "invalid_request") return "Invalid trade request";
		if (status == "manual_search_required") return "Automatic search paused to reserve trade requests";
		if (status == "rate_limited") return "Trade request limit reached";
		if (status == "invalid_filters" || status == "invalid_query") return "Invalid trade filters";
		if (status == "invalid_league") return "League unavailable";
		if (status == "provider_unavailable") return "Trade service unavailable";
		if (status == "catalog_unavailable") return "Trade catalog unavailable";
		if (status == "invalid_response") return "Invalid response from the trade service";
		if (status == "search_expired" || status == "invalid_offset") return "Results expired. Refresh the search.";
		return status;
	}

	struct Usage : View
	{
		[[retinue::ViewBuilder]]
		auto body() const
		{
			auto& q = host().quota();
			if (q.usage > 0 || q.seconds > 0)
			{
				ZStack(q.seconds ? Alignment::trailing : Alignment::leading)
				{
					RoundedRectangle{.cornerRadius = 3}.fill({0xff0b0b0b}).frame({.width = 400, .height = 6});
					RoundedRectangle{.cornerRadius = 3}
						.fill({0xff766d4e})
						.frame({.width = 400 * std::clamp(q.usage, 0., 1.), .height = 6});
				}
				.animation({std::chrono::milliseconds(300), Curve::ease_out}, q.usage)
					.help(q.seconds ? "Trade requests are cooling down" :
									  "Trade request usage. A full bar requires a short cooldown.");
			}
		}
	};
} // namespace retinue::poe2::companion::views
