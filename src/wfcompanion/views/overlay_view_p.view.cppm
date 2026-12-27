module;
#include <optional>
#include <string>
#include <utility>

module retinue.wf.overlay:overlay_view_p;
import :model;
import :style_p;
import :kiosk_p;
import :relics_view_p;
import :status_plaque_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct OverlayView : View
	{
		Overlay model;
		Viewport viewport;
		std::optional<paint::Image> background;

		auto body() const
		{
			return ZStack(Alignment::topLeading)
			{
				if (background)
				{
					auto const& image = *background;
					Image(image).resizable().frame(
						{.width = double(viewport.width), .height = double(viewport.height)});
				}
				RelicsView{.model = model, .viewport = viewport};
				Kiosk{.price = model.tooltip, .viewport = viewport};
				StatusPlaque{.notice = model.notice};
			}
			.frame({.width = double(viewport.width),
					   .height = double(viewport.height),
					   .alignment = Alignment::topLeading})
				.clipped()
				.onTapGesture([model = model] { model.deactivate(); })
				.allowsHitTesting(model.interactive());
		}
	};
} // namespace retinue::wf::views
