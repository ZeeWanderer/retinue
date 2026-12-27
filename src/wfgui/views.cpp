module retinue.wfgui.app;
import :style_p;
import :root_p;

namespace retinue::wfgui
{
	ui::ViewTree Workbench::compose()
	{
		return views::Root{}.environment<views::App>(this).environment<ui::FontFamilies>(resources.fonts).mount();
	}
} // namespace retinue::wfgui
