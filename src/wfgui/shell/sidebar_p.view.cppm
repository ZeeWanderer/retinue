module;
#include <algorithm>
#include <cstdint>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:sidebar_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct NavigationStyle
	{
		bool active;
		auto body(auto content, ButtonState state) const
		{
			bool emphasized = active || state.isHovered;
			return std::move(content)
			    .opacity(active || state.isKeyboardFocused ? 1. :
						 state.isHovered                   ? .82 :
															 .55)
			    .overlay(Alignment::trailing)
			{
				Rectangle{}.fill(active ? ink : Color{0xffccccce}).width(3).opacity(emphasized ? 1. : 0.);
			}
			.border(ink, {.width = state.isKeyboardFocused ? 1. : 0., .cornerRadius = 5});
		}
	};

	struct Sidebar : View
	{
		static constexpr double expanded = 142, compact = 52;
		Size size;

		static std::string offline_note(std::uint64_t saved)
		{
			if (!saved) return {};
			std::string note = "\nOffline inventory";
			auto seconds = std::time_t(saved / 1000);
			std::tm local{};
			char date[32]{};
			if (localtime_r(&seconds, &local) && std::strftime(date, sizeof(date), " - %Y-%m-%d %H:%M", &local))
				note += date;
			return note;
		}

		auto body() const
		{
			auto w = app();
			auto width = size.width;
			auto& feed = w->arsenal();
			auto player = feed.value && feed.value->profile ? &*feed.value->profile : nullptr;
			auto progress = (width - compact) / (expanded - compact);
			auto loading = !player && feed.loading;
			auto name = player && !player->name.empty() ? player->name : loading ? "Loading..." : "Player";
			auto rank = player && player->level ? std::to_string(*player->level) : "-";
			auto summary = !player ? (loading ? "Loading player data..." : "Player data unavailable") :
			                         name + " - Mastery Rank " + (player->level ? rank : "unavailable");
			auto saved = feed.value ? feed.value->offline_at_ms : 0;
			auto identity = 49. + 31. * progress;
			auto gap = 8. + 14. * progress;
			auto step = std::clamp((size.height - 8 - identity - gap - 60) / 6., 0., 49.);
			auto nav = [w, width, progress, step](Page page, std::string title, std::string_view image)
			{
				auto current = w->navigation->page() == page;
				bool settings = page == Page::settings;
				auto h = settings ? 40. : std::min(40., step);
				auto caption = title;
				if (auto space = caption.find(' '); space != std::string::npos)
				{
					if (h < 38) caption.resize(space);
					else caption[space] = '\n';
				}
				return Button(
					[w, page]
					{
						w->select(page);
						if (page == Page::foundry) w->collection(page).editing.set(true);
						if (page == Page::settings) w->settingsRefresh.set(true);
					})
				{
					HStack({.spacing = 2})
					{
						Rectangle{}.fill(ink).frame({.width = 21, .height = 21}).mask()
						{
							icon(image, 21);
						}
						.frame({.width = 36, .height = h});
						Text(caption)
							.font(14)
							.foregroundStyle(ink)
							.multiline()
							.fixedSize()
							.inspectionID<"sidebar.caption">()
							.frame({.width = width - compact, .height = h, .alignment = Alignment::leading})
							.clipped()
							.opacity(progress);
					}
					.padding({.leading = 8}).frame({.width = width, .height = h, .alignment = Alignment::leading});
				}
				.buttonStyle(NavigationStyle{current}).help(title);
			};
			VStack()
			{
				Button([w] { w->select(Page::mastery); })
				{
					VStack({.spacing = 2})
					{
						icon("ui/mastery_rank", 36).overlay(Alignment::bottomTrailing)
						{
							label(rank, 15).padding(2).background(canvas, {.cornerRadius = 6});
						};
						VStack({.spacing = 2})
						{
							label(name, 13).width(expanded - 12);
							if (player && (player->credits || player->platinum))
							{
								HStack({.spacing = 8})
								{
									if (player->credits)
									{
										label(amount(*player->credits), 12, muted);
									}
									if (player->platinum)
									{
										counter("warframe/platinum", amount(*player->platinum), 12);
									}
								};
							}
						}
						.fixedSize()
							.frame({.height = 31 * progress, .alignment = Alignment::top})
							.clipped()
							.opacity(progress);
					}
					.frame({.width = width - 6, .height = identity}).clipped().overlay(Alignment::topTrailing)
					{
						if (saved)
						{
							label("Offline", 10, muted)
								.padding(3)
								.background(canvas, {.cornerRadius = 5})
								.opacity(progress);
						}
					};
				}
				.buttonStyle(Tint{panel, 8})
					.inspectionID<"player">()
					.help(summary + offline_note(saved))
					.padding({.top = 8, .bottom = gap});
				VStack({.spacing = std::max(0., step - 40.)})
				{
					nav(Page::foundry, "Foundry", "ui/nav_foundry");
					nav(Page::mastery, "Mastery Helper", "ui/nav_mastery");
					nav(Page::inventory, "Inventory", "ui/nav_inventory");
					nav(Page::relics, "Relic Planner", "ui/nav_relic");
					nav(Page::market, "Market", "ui/market");
					nav(Page::builds, "Build Planner", "ui/nav_builds");
				};
				Spacer();
				nav(Page::settings, "Settings", "ui/settings").padding({.bottom = 12});
			}
			.frame({.width = width, .height = size.height}).clipped();
		}
	};
} // namespace retinue::wfgui::views
