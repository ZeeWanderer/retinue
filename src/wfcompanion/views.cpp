module;
#include <optional>
#include <utility>

module retinue.wf.overlay;
import :style_p;
import :overlay_view_p;

namespace retinue::wf
{
	ui::ViewTree Overlay::compose(Assets art, Viewport viewport, std::optional<paint::Image> background) const
	{
		return views::OverlayView{.model = *this, .viewport = viewport, .background = std::move(background)}
		    .environment<views::Artwork>(std::move(art))
		    .mount();
	}
} // namespace retinue::wf
