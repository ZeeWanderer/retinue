module;
#include <optional>
#include <string>
#include <utility>

module retinue.wf.overlay:kiosk_p;
import :model;
import :style_p;
import :tooltip_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct Kiosk : View
	{
		Observable<std::optional<PriceTag>> price;
		Viewport viewport;
		bool operator==(Kiosk const&) const = default;

		auto body() const
		{
			return Group()
			{
				if (auto& tag = price(); tag && fits(*tag, viewport))
				{
					Tooltip{.tag = *tag, .viewport = viewport};
				}
			};
		}
	};
} // namespace retinue::wf::views
