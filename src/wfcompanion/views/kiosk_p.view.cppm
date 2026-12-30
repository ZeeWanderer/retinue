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

		auto body() const
		{
			if (auto& tag = price(); tag && fits(*tag, viewport))
			{
				Tooltip{.tag = *tag, .viewport = viewport};
			}
		}
	};
} // namespace retinue::wf::views
