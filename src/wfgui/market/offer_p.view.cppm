module;
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:offer_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct OfferRow : View
	{
		double width;
		service::PublicBook::Offer offer;
		std::string message;
		auto body() const
		{
			auto w = app();
			Button([w, message = message] { w->whisper(message); })
			{
				HStack()
				{
					VStack({.spacing = 1, .alignment = HorizontalAlignment::leading})
					{
						auto player = width - 148;
						label(offer.user.empty() ? "Unknown player" : offer.user, 14)
							.frame({.width = player, .alignment = Alignment::leading});
						auto status = offer.status == "ingame" ? "In game" :
						              offer.status == "online" ? "Online" :
						                                         offer.status;
						label(status, 12, green).frame({.width = player, .alignment = Alignment::leading});
					};
					label(std::to_string(offer.quantity), 13).width(46);
					auto lot = offer.per_trade > 1 ? " / " + std::to_string(offer.per_trade) : "";
					counter("warframe/platinum", std::to_string(offer.platinum) + lot).width(86);
				}
				.frame({.width = width, .height = 41});
			}
			.buttonStyle(Tint{tile, 5}).allowsHitTesting(!message.empty()).help("Copy trade whisper");
		}
	};
} // namespace retinue::wfgui::views
