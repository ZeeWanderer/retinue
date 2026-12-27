module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <array>

module retinue.wfgui.app:title_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Title : View
	{
		double width;
		auto body() const
		{
			static constexpr std::array names{
				"Foundry", "Mastery Helper", "Inventory", "Relic Planner", "Market", "Build Planner", "Settings"};
			auto w = app();
			auto& note = w->banner().empty() ? w->offline() : w->banner();
			auto maximized = w->screen->maximized;
			return HStack({.spacing = 5})
			{
				tool("ui/panel-left", w->navigation->compact() ? "Show navigation rail" : "Hide navigation rail",
					[w] { w->navigate([](Navigation& n) { n.toggle_left(); }); })
					.allowsHitTesting(width >= 720);
				label("Retinue", 18);
				label("/", 16, muted);
				label(names[unsigned(w->navigation->page())], 16, muted);
				Spacer();
				if (!note.empty())
				{
					label(note, 13, red).width(std::max(0., width - 555)).help(note);
				}
				tool("ui/refresh", "Refresh (F5)", [w] { w->refresh(); });
				HStack()
				{
					tool("ui/zoomout", "Zoom out", [w] { w->zoom_out(); }, 25).disabled(w->scale() <= 75);
					Button([w] { w->scale_to(100); })
					{
						label(std::to_string(w->displayed_scale()) + "%", 14).width(42);
					}
					.help(w->scale_help());
					tool("ui/zoomin", "Zoom in", [w] { w->scale_to(w->scale() + 5); }, 25).disabled(w->scale() >= 200);
				}
				.padding(Edge::horizontal, 8);
				tool("ui/panel-right", w->navigation->visible() ? "Hide activity rail" : "Show activity rail",
					[w] { w->navigate([](Navigation& n) { n.toggle_right(); }); });
				HStack()
				{
					tool("ui/window-minimize", "Minimize",
						[w]
						{
							if (w->surface) w->surface->minimize();
						});
					tool(maximized ? "ui/window-restore" : "ui/window-maximize", maximized ? "Restore" : "Maximize",
						[w, maximized]
						{
							if (w->surface) w->surface->maximize(!maximized);
						});
					tool("ui/window-close", "Close", [w] { w->closing = true; });
				};
			}
			.frame({.width = width - 16, .height = 40}).padding(Edge::horizontal, 8);
		}
	};
} // namespace retinue::wfgui::views
