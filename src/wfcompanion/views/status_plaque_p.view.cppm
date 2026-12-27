module;
#include <optional>
#include <string>
#include <utility>

module retinue.wf.overlay:status_plaque_p;
import :model;
import :style_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct StatusPlaque : View
	{
		Observable<std::optional<Notice>> notice;
		bool operator==(StatusPlaque const&) const = default;

		auto body() const
		{
			return Group()
			{
				if (auto const& value = notice(); value)
				{
					auto const& message = *value;
					VStack({.spacing = 8, .alignment = HorizontalAlignment::leading})
					{
						Text(message.title).font(13);
						Text(message.line).font(16).foregroundStyle({0xffb3daf9});
						Text(message.hint).font(12).foregroundStyle(muted);
					}
					.padding(10)
						.frame({.width = 420, .height = 90, .alignment = Alignment::leading})
						.background({0xf00e1014}, {.cornerRadius = 6})
						.padding({.top = 18, .leading = 18});
				}
			};
		}
	};
} // namespace retinue::wf::views
