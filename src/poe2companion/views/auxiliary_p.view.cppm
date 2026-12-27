module;
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:auxiliary_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :usage_p;
import :panel_style_p;
import :saved_searches_p;
import :preferences_p;
import :notes_p;
import :presets_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Auxiliary : View
	{
		Panel panel;
		auto body() const
		{
			auto& m = host().model();
			bool library = panel == Panel::library;
			bool settings = panel == Panel::settings;
			auto width = panel_width(panel, m.settings_page);
			auto& window = currentWindow();
			auto inset = settings ? 8. : 10.;
			auto message = m.top() != panel               ? std::string{} :
			               library && m.editor.committing ? "Saving..." :
			               m.status.empty() && library ? trade_notice(m.library_source().trade_view.transfer_message) :
			                                             m.status;
			auto& scroll = library ? m.library_scroll : settings ? m.settings_scroll : m.front().rows;
			auto title = ZStack(Alignment::trailing)
			{
				caption(panel_title(panel, m))
					.minimumScaleFactor(.8)
					.frame({.width = (width - 56), .height = 28})
					.clipped()
					.width(width)
					.background({0xff171512})
					.gesture(host().drag(panel));
				closeButton(perform(&Model::shortcut, Shortcut::close));
			};
			return ScrollView({{width, window.available.height}, 6, brass}, scroll)
			{
				VStack()
				{
					std::move(title);
					rule(width);
				};
				VStack()
				{
					if (library)
					{
						SavedSearches{}.disabled(m.editor.committing.has_value());
					}
					if (panel == Panel::notebook)
					{
						Notes{};
					}
					if (panel == Panel::commands || panel == Panel::stash)
					{
						Presets{};
					}
					if (settings)
					{
						Preferences{};
					}
				}
				.padding({.top = 7, .bottom = 8, .leading = inset});
				if (!message.empty())
				{
					section(message, width - 20, warning);
				}
			}
			.background(stone).border(edge).blocksPointerEvents();
		}
	};
} // namespace retinue::poe2::companion::views
