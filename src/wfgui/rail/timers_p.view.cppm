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

module retinue.wfgui.app:timers_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline std::uint64_t wall_ms()
	{
		using namespace std::chrono;
		return std::uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
	}

	inline auto countdown(std::uint64_t expiry, double width, double font = 14, Color color = ink)
	{
		using namespace std::chrono;
		return TimelineView(
			[expiry, width, font, color](TimelineContext& tick)
			{
				auto now = wall_ms();
				auto left = expiry > now ? expiry - now : 0;
				auto seconds = left / 1000;
				auto unit = seconds >= 86400 ? 3600000 : seconds >= 3600 ? 60000 : 1000;
				if (left) tick.next = tick.now + milliseconds(std::min(left, left % unit + 1));
				auto time = !expiry          ? std::string("--") :
				            seconds >= 86400 ? std::format("{}d {}h", seconds / 86400, seconds / 3600 % 24) :
				            seconds >= 3600  ? std::format("{}h {}m", seconds / 3600, seconds / 60 % 60) :
				                               std::format("{}m {}s", seconds / 60, seconds % 60);
				return label(time, font, color).width(width);
			});
	}

	struct TimerStrip : View
	{
		double width;
		using Entry = service::Calendar::Entry;
		static Entry const* event(service::Calendar const* page, std::string_view kind, std::uint64_t now)
		{
			Entry const* found = nullptr;
			if (page)
				for (auto& e : page->items)
					if (e.kind == kind && e.expiry_ms > now && (!found || e.starts_ms < found->starts_ms)) found = &e;
			return found;
		}
		static std::string details(Entry const* event, std::string_view name, std::uint64_t now)
		{
			if (!event) return std::string(name) + ": schedule unavailable";
			auto start = event->starts_ms > now;
			auto when = start ? event->starts_ms : event->expiry_ms;
			auto at = std::chrono::sys_seconds(std::chrono::seconds(when / 1000));
			return std::format("{}{} {} {:%b %d, %H:%M} UTC", name, event->node.empty() ? "" : " at " + event->node,
				start ? "starts" : "ends", at);
		}

		double column_width() const
		{
			return (width - 10) / 2;
		}

		static constexpr double capsuleInset = 12;
		static auto capsule_text(std::string text)
		{
			return Text(std::move(text)).font(14).foregroundStyle(ink).minimumScaleFactor(.7);
		}

		static auto trader(std::shared_ptr<service::Calendar const> page, FrameOptions capsule)
		{
			using namespace std::chrono;
			return TimelineView(
				[page = std::move(page), capsule](TimelineContext& tick)
				{
					// A cached visit can start or finish without another calendar reply.
					auto now = wall_ms();
					auto baro = event(page.get(), "baro", now);
					bool active = baro && baro->starts_ms <= now;
					auto expiry = baro ? (active ? baro->expiry_ms : baro->starts_ms) : 0;
					auto left = baro ? expiry - now : 0;
					auto hours = left / 3600000;
					auto unit = hours ? 3600000 : 60000;
					if (left) tick.next = tick.now + milliseconds(std::min(left, left % unit + 1));
					auto text = !expiry ? "- - -" :
					            !hours  ? std::format("Baro {} {}m", active ? "leaves in" : "in", left / 60000) :
					            active  ? std::format("Baro leaves in {}h", hours) :
					                      std::format("Baro in {}d {}h", hours / 24, hours % 24);
					return capsule_text(std::move(text))
					    .padding(Edge::horizontal, capsuleInset)
					    .frame(capsule)
					    .background(active ? Color{0xff24675d} : tile, {.cornerRadius = 13})
					    .help(details(baro, "Baro Ki'Teer", now));
				});
		}

		auto cycle(service::Calendar const* page, std::string name, std::string id) const
		{
			auto half = column_width();
			auto space = half - 55;
			auto phase = std::string("--");
			std::uint64_t expiry = 0;
			if (page)
				for (auto& entry : page->items)
					if (entry.id == id)
					{
						phase = entry.phase;
						for (char& c : phase)
							if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
						expiry = entry.expiry_ms;
						break;
					}
			auto artwork = icon("activity/" + id, 35);
			return HStack()
			{
				Group()
				{
					if (id == "cetus")
					{
						artwork.clipShape(Circle{});
					}
					else
					{
						artwork;
					}
				}
				.frame({.width = 49, .height = 49}).background(tile, {.cornerRadius = 24.5});
				VStack({.spacing = 2})
				{
					HStack({.spacing = 4})
					{
						label(name, 13, muted);
						Text(phase).font(Font{14, 1}).foregroundStyle(ink);
					}
					.frame({.width = space, .height = 20});
					countdown(expiry, space);
				}
				.width(space);
			}
			.frame({.width = half, .height = 49, .alignment = Alignment::leading})
				.background(canvas, {.cornerRadius = 24.5});
		}

		auto body() const
		{
			auto page = app()->calendar->value;
			auto now = wall_ms();
			auto resurgence = event(page.get(), "resurgence", now);
			auto half = column_width();
			auto badge = std::min(half, 166.);
			FrameOptions capsule{.width = badge, .height = 26};
			constexpr double aya = 18, gap = 4;
			auto caption = std::max(0., badge - 2 * capsuleInset - aya - gap);
			return VStack({.spacing = 7})
			{
				HStack({.spacing = 6})
				{
					HStack({.spacing = gap})
					{
						icon("activity/aya", aya);
						capsule_text("Prime Resurgence").frame({.maxWidth = caption});
					}
					.frame(capsule)
						.background(accent, {.cornerRadius = 13})
						.help(details(resurgence, "Prime Resurgence", now))
						.inspectionID<"rail.resurgence">()
						.width(half);
					trader(page, capsule).inspectionID<"rail.baro">().width(half);
				}
				.width(width);
				HStack({.spacing = 6})
				{
					cycle(page.get(), "EARTH", "earth");
					cycle(page.get(), "CETUS", "cetus");
				};
				HStack({.spacing = 6})
				{
					cycle(page.get(), "VALLIS", "vallis");
					cycle(page.get(), "CAMBION", "cambion");
				};
			};
		}
	};
} // namespace retinue::wfgui::views
