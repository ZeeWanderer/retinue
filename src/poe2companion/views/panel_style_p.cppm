module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:panel_style_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	inline double settings_width(SettingsPage page)
	{
		switch (page)
		{
		case SettingsPage::profiles: return 440;
		case SettingsPage::warnings: return 392;
		case SettingsPage::session:
		case SettingsPage::offers:
		case SettingsPage::window:
		case SettingsPage::replies: return 410;
		default: return 280;
		}
	}
	inline constexpr double library_width = 450;
	inline double panel_width(Panel panel, SettingsPage page)
	{
		switch (panel)
		{
		case Panel::settings: return settings_width(page);
		case Panel::notebook:
		case Panel::commands:
		case Panel::stash: return 532;
		case Panel::library: return library_width;
		case Panel::evaluate: return 562;
		default: return 424;
		}
	}

	inline WindowPlacement panel_placement(Panel panel, Model const& m, Size screen)
	{
		if (is_recap(panel))
		{
			bool mini = panel == Panel::recap_mini;
			return {.minimumSize = {std::min(screen.width, mini ? 832. : 1024.),
						std::min(screen.height, mini ? 310. : 584.)},
				.alignment = Alignment::center};
		}
		if (panel == Panel::library || panel == Panel::market)
		{
			bool side = m.primary.item();
			auto width = panel == Panel::market && m.market.evaluation() ?
			                 panel_width(Panel::evaluate, m.settings_page) :
			                 library_width;
			return {.minimumSize = {width, 380},
				.alignment = side ? Alignment::topTrailing : Alignment::top,
				.insets = {.top = 64, .trailing = side ? 12. : 0.}};
		}
		bool settings = panel == Panel::settings;
		return {.minimumSize = {panel_width(panel, m.settings_page), 640},
			.alignment = settings ? Alignment::topTrailing : Alignment::top,
			.insets = settings ? EdgeInsets{.top = 8, .trailing = 8} : EdgeInsets{.top = 32}};
	}

	inline std::string panel_title(Panel panel, Model const& m)
	{
		if (panel == Panel::settings)
			return m.settings_page == SettingsPage::session || m.settings_page == SettingsPage::offers ?
			           m.log_title() :
			           "Retinue - Settings";
		if (panel == Panel::notebook)
			return !m.editing                       ? "Notes and images" :
			       m.content.page != NotePage::edit ? m.editing->title :
			       m.active                         ? "Edit note" :
			                                          "Add note";
		if (panel == Panel::library)
		{
			if (!m.library_source().trade_view.preview.empty()) return "Market - Import";
			switch (m.market_page)
			{
			case MarketPage::folder_edit: return "Market - Folder";
			case MarketPage::folders: return "Market - Folders";
			case MarketPage::links: return "Market - Links and import";
			case MarketPage::edit: return m.editor.entry ? "Market - Edit search" : "Market - Save search";
			default:
				return m.library_source().trade_view.draft.league.empty() ?
				           "PoE2 - Market" :
				           "PoE2 - Market (" + m.library_source().trade_view.draft.league + ")";
			}
		}
		return "Stash searches and commands";
	}
} // namespace retinue::poe2::companion::views
