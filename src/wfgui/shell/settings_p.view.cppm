module;
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:settings_p;
import :model;
import :style_p;
import :storage_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Settings : View
	{
		Size size;
		auto body() const
		{
			auto w = app();
			auto policy = w->policy->value;
			auto mode = [policy, w](service::Mode value, std::string title)
			{
				return Button(title, [w, value] { w->notifications(value); })
				    .buttonStyle(Pill{103, policy && policy->mode == value})
				    .allowsHitTesting(policy && !w->policy_busy() && !w->rules() && w->policy->error.empty());
			};
			return ScrollView({.limit = size}, w->settings_scroll)
			{
				VStack({.spacing = 18, .alignment = HorizontalAlignment::leading})
				{
					label("Interface scale", 19);
					HStack({.spacing = 7})
					{
						tool("ui/zoomout", "Zoom out", [w] { w->zoom_out(); }).disabled(w->scale() <= 75);
						label(std::to_string(w->displayed_scale()) + "%", 17).width(61);
						tool("ui/zoomin", "Zoom in", [w] { w->scale_to(w->scale() + 5); }).disabled(w->scale() >= 200);
						Button("Reset", [w] { w->scale_to(100); }).buttonStyle(Pill{90});
						if (w->displayed_scale() != w->scale())
						{
							label("Preferred: " + std::to_string(w->scale()) + "%", 14, muted);
						}
					}
					.inspectionID<"settings.scale">();
					label("Fissure notifications", 19);
					HStack({.spacing = 8})
					{
						mode(service::Mode::off, "Off");
						mode(service::Mode::session, "GUI only");
						mode(service::Mode::persistent, "Always on");
					};
					if (w->rules())
					{
						label("Unsaved rules in Timers & Events", 14, gold);
					}
					if (!w->policy->error.empty())
					{
						label(std::string(w->policy->error), 14, red);
					}
					label("Game data", 19);
					label(w->arsenal->value && !w->arsenal->value->version.empty() ?
							  "Catalog: " + w->arsenal->value->version :
							  "Catalog unavailable",
						14, muted);
					Button("Refresh data", [w] { w->refresh(); })
						.buttonStyle(Pill{140, true})
						.focused(w->settingsRefresh);
					Storage{.width = std::min(600., size.width - 60)}.inspectionID<"settings.storage">();
				}
				.frame({.width = size.width - 60, .alignment = Alignment::leading}).padding(24);
			};
		}
	};
} // namespace retinue::wfgui::views
