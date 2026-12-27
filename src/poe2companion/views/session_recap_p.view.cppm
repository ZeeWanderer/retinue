module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:session_recap_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :trade_history_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct SessionRecap : View
	{
		static std::string duration(std::uint64_t ms)
		{
			return std::format("{}:{:02}:{:02}", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60);
		}
		static std::string net(std::optional<std::int64_t> value)
		{
			return value ? std::format("{:+}", *value) : "-";
		}
		static auto elapsed(std::string prefix, std::uint64_t total, std::uint64_t observed, double width)
		{
			return Group()
			{
				if (observed)
				{
					TimelineView(std::chrono::seconds(1),
						[prefix, total, observed, width](auto)
						{
							auto now = std::chrono::system_clock::now().time_since_epoch();
							auto ms = std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
							// Don't project past a missed heartbeat or a wall-clock adjustment.
							auto age = ms > observed ? std::min<std::uint64_t>(ms - observed, 60000) : 0;
							return section(prefix + duration(total + age), width);
						});
				}
				else
				{
					section(prefix + duration(total), width);
				}
			};
		}
		static auto visit(
			std::string name, service::ExileProgress::Totals const& t, Color color, std::uint64_t observed = 0)
		{
			return HStack()
			{
				section(std::move(name), 140, color);
				elapsed("", t.elapsed_ms, observed, 65);
				section(net(t.net_xp), 76);
				section(net(t.net_gold), 65);
				section(std::to_string(t.deaths), 42);
			};
		}
		auto body() const
		{
			auto& m = host().model();
			auto& data = host().recap();
			auto& s = m.files.settings;
			auto page = m.preferences.recap;
			auto settings = host().model.project();
			auto confirm = m.preferences.confirm_restart;
			return VStack({.spacing = 6})
			{
				HStack({.spacing = 6})
				{
					ui::Picker(host().model.project<&Model::preferences, &PreferenceEditor::recap>(),
						selectPreference(&Model::recap_page))
					{
						Text("Overview").tag(RecapPage::summary);
						Text("Areas").tag(RecapPage::areas);
						Text("Trades").tag(RecapPage::trades);
					}
					.pickerStyle(PanelTab{126});
				};
				if (page == RecapPage::trades)
				{
					TradeHistory{.session_only = true};
				}
				else if (data.progress)
				{
					auto& p = *data.progress;
					VStack()
					{
						if (!host().banner().area_context.empty())
						{
							caption(host().banner().area_context, ink, 13)
								.minimumScaleFactor(.85)
								.frame({.width = 388, .height = 24})
								.clipped();
						}
						HStack()
						{
							section("Area", 140, gold);
							section("Time", 65, gold);
							section("Net XP", 76, gold);
							section("Gold", 65, gold);
							section("Deaths", 42, gold);
						};
						rule(388);
						if (p.current)
						{
							visit(p.current->area.name, p.current->totals, selected, data.observed_ms);
						}
						if (page == RecapPage::areas)
						{
							rows(p.recent,
								[](auto& entry, unsigned) { return visit(entry.area.name, entry.totals, ink); });
							if (p.recent.empty())
							{
								caption("No completed areas").height(36);
							}
						}
						else
						{
							visit("Session", p.session, ink, data.observed_ms);
							rule(388);
							HStack()
							{
								elapsed("Town   ", p.town_ms, p.current && p.current->area.town ? data.observed_ms : 0,
									130);
								elapsed("Field   ", p.field_ms,
									p.current && !p.current->area.town ? data.observed_ms : 0, 130);
								section(std::format("{} areas completed", p.completed), 128);
							};
							if (p.xp_per_hour)
							{
								caption(std::format("{} XP/h", *p.xp_per_hour), ink, 14).height(32);
							}
						}
					};
				}
				else
				{
					caption("Session data unavailable").height(36);
				}
				rule(388);
				HStack({.spacing = 6})
				{
					Toggle("Area log", settings.project<&Model::files, &Workspace::settings, &Settings::area_log>(),
						perform(&Model::toggle_setting, Setting::area_log))
						.toggleStyle(PreferenceStyle{126});
					Button("AFK: " + s.recap, perform(&Model::toggle_setting, Setting::recap))
						.buttonStyle(PanelButton{126});
					Toggle("Mini", settings.project<&Model::files, &Workspace::settings, &Settings::mini>(),
						perform(&Model::toggle_setting, Setting::mini))
						.toggleStyle(PreferenceStyle{126});
				};
				HStack({.spacing = 6})
				{
					Button("Back", perform(&Model::settings_screen, SettingsPage::main)).buttonStyle(PanelButton{72});
					Button("League: " + (s.league.empty() ? "Automatic" : s.league),
						perform(&Model::toggle_setting, Setting::league))
						.buttonStyle(PanelButton{154})
						.disabled(s.league.empty());
					if (m.restarting)
					{
						caption("Restarting...").width(152);
					}
					else if (data.progress)
					{
						Button(confirm ? "Confirm restart" : "Restart session",
							perform(&Model::restart_session, confirm.value_or(data.cursor), bool(confirm)))
							.buttonStyle(PanelButton{152, confirm ? warning : ink});
					}
				};
			};
		}
	};
} // namespace retinue::poe2::companion::views
