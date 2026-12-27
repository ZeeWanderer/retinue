module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:search_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct PrimaryButton
	{
		bool search{}, waiting{};
		auto body(Text label, ButtonState state) const
		{
			bool lit = waiting || state.isHovered;
			return ZStack()
			{
				std::move(label)
					.font({.size = 14, .family = 2})
					.foregroundStyle(lit ? ink : pale)
					.frame({.width = 390, .height = 30})
					.border(lit ? brass : edge, {.cornerRadius = 3})
					.frame({.width = 400, .height = 40})
					.background(state.isPressed ? stone :
								lit             ? Color{0xff302b22} :
												  Color{0xff171512},
						{.cornerRadius = 4})
					.border(lit ? gold : Color{0xff7c724c}, {.cornerRadius = 4});
				if (search)
				{
					HStack()
					{
						sprite(lit ? "search-left-highlight" : "search-left-idle", 24, 20);
						Spacer();
						sprite(lit ? "search-right-highlight" : "search-right-idle", 24, 20);
					}
					.width(418);
				}
			}
			.frame({.width = 400, .height = 40});
		}
	};

	struct Search : View
	{
		auto body() const
		{
			auto wait = windowState().trade_view.fetching();
			auto seconds = host().quota->seconds;
			return Button(wait    ? "Searching..." :
						  seconds ? "Search " + std::to_string(seconds) + "s" :
									"Search",
				perform(&Model::search))
			    .buttonStyle(PrimaryButton{.search = true, .waiting = wait})
			    .disabled(wait || seconds);
		}
	};
} // namespace retinue::poe2::companion::views
