module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:activity_p;
import :model;
import :style_p;
import :timers_p;
import :missions_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Activity : View
	{
		Size size;
		static auto mode(Difficulty value, std::string image, std::string help)
		{
			auto w = app();
			auto selected = w->difficulty() == value;
			return Button(
				[w, value]
				{
					if (w->difficulty.set(value)) w->activity_scroll.set(0);
				})
			{
				Rectangle{}.fill(selected ? ink : muted).frame({.width = 17, .height = 17}).mask()
				{
					icon(image, 17);
				}
				.frame({.width = 26, .height = 26});
			}
			.buttonStyle(Tint{selected ? Color{0xff39415e} : tile, 5}).help(std::move(help));
		}

		static auto alert()
		{
			auto w = app();
			auto& policy = w->policy();
			bool busy = w->policy_busy();
			bool editing = w->rules().has_value();
			auto text = busy ? "..." : policy.value ? alert_name(policy.value->mode) : "--";
			return Button([w](Rect anchor) { w->open_alert(anchor, AlertField::lifetime); })
			{
				HStack({.spacing = 5})
				{
					icon("ui/notification", 18);
					label(text, 13).width(28);
					icon("ui/chevron-down", 13);
				}
				.frame({.width = 79, .height = 26});
			}
			.buttonStyle(Tint{.radius = 6})
				.focused(w->alertButton, AlertInvoker{AlertField::lifetime})
				.allowsHitTesting(policy.value && !busy && !editing && policy.error.empty())
				.help(editing ? "Apply or cancel the rule edits first" : "Fissure notifications");
		}

		auto body() const
		{
			auto w = app();
			auto& calendar = w->calendar();
			auto& fissures = w->fissures();
			bool disconnected = !w->offline().empty();
			bool cached = (calendar.value && (disconnected || calendar.loading)) ||
			              (fissures.value && (disconnected || fissures.loading));
			auto width = size.width;
			return VStack({.spacing = 9})
			{
				TimerStrip{.width = width}.inspectionID<"rail.timers">();
				VStack()
				{
					HStack({.spacing = 9})
					{
						label("Void fissures", 17);
						Spacer();
						alert().inspectionID<"rail.alerts">();
						HStack({.spacing = 3})
						{
							mode(Difficulty::all, "ui/all", "All fissures");
							mode(Difficulty::normal, "ui/normal", "Normal fissures");
							mode(Difficulty::steel, "ui/steel", "Steel Path fissures");
						};
					}
					.frame({.width = width - 12, .height = 29}).width(width).background(tile, {.cornerRadius = 8});
					if (cached)
					{
						label(disconnected ? "Disconnected - showing cached events" : "Refreshing cached events", 13,
							gold)
							.height(22)
							.inspectionID<"rail.cached">();
					}
					Missions{.size = {width, size.height - 176 - (cached ? 22 : 0)}}.inspectionID<"rail.missions">();
				}
				.background(tile, {.cornerRadius = 8});
			};
		}
	};
} // namespace retinue::wfgui::views
