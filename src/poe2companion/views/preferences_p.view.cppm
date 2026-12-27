module;
#include <array>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:preferences_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :default_filter_p;
import :current_filters_p;
import :profiles_p;
import :warnings_p;
import :shortcuts_p;
import :offer_manager_p;
import :session_recap_p;
import :offer_preferences_p;
import :replies_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Preferences : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& p = m.files.settings;
			auto settings = host().model.project();
			auto page = [](std::string title, SettingsPage mode)
			{
				return Button(std::move(title), perform(&Model::settings_screen, mode)).buttonStyle(PanelButton{264});
			};
			auto link = [](std::string title, Panel mode)
			{
				return Button(std::move(title), perform(&Model::open, mode)).buttonStyle(PanelButton{264});
			};
			auto current = m.settings_page;
			auto& front = m.front();
			bool active = front.evaluation() && front.trade_view.item && !front.trade_view.choosing_variant();
			auto lang = p.language;
			if (!lang.empty() && lang[0] >= 'a' && lang[0] <= 'z') lang[0] -= 32;
			return VStack({.spacing = 6})
			{
				if (current == SettingsPage::evaluate || current == SettingsPage::market)
				{
					if (active && ((current == SettingsPage::market) == (front.panel == Panel::market)))
					{
						CurrentFilters{}.environment<WindowPane>(m.foreground);
						rule(264);
					}
					section(
						current == SettingsPage::evaluate ? "Evaluate - Search defaults" : "Market - Search defaults",
						264, pale);
					DefaultFilter{.option = SearchOption::price};
					if (current == SettingsPage::evaluate)
					{
						DefaultFilter{.option = SearchOption::listed};
					}
					DefaultFilter{.option = SearchOption::status};
					if (current == SettingsPage::evaluate)
					{
						page("Evaluate profiles", SettingsPage::profiles);
					}
					else
					{
						Button("Market - Saved searches", perform(&Model::show_market)).buttonStyle(PanelButton{264});
					}
				}
				if (current == SettingsPage::main)
				{
					VStack({.spacing = 6})
					{
						HStack()
						{
							section("UI scale", 118);
							Button("-", perform(&Model::toggle_setting, Setting::smaller)).buttonStyle(PanelButton{36});
							caption(std::format("{:.0f}%", p.scale * 100), ink).width(74);
							Button("+", perform(&Model::toggle_setting, Setting::larger)).buttonStyle(PanelButton{36});
						};
						if (active)
						{
							CurrentFilters{}.environment<WindowPane>(m.foreground);
						}
						Toggle("XP per hour", settings.project<&Model::files, &Workspace::settings, &Settings::xp>(),
							perform(&Model::toggle_setting, Setting::xp))
							.toggleStyle(PreferenceStyle{});
						Toggle("Corner button",
							settings.project<&Model::files, &Workspace::settings, &Settings::corner>(),
							perform(&Model::toggle_setting, Setting::corner))
							.toggleStyle(PreferenceStyle{});
						page("Session recap", SettingsPage::session);
						page("Evaluate settings", SettingsPage::evaluate);
						page("Market settings", SettingsPage::market);
						Button("Market - Saved searches", perform(&Model::show_market)).buttonStyle(PanelButton{264});
						page("Evaluate profiles", SettingsPage::profiles);
						page("Waystone warnings", SettingsPage::warnings);
						HStack()
						{
							section("Trade website", 104);
							Button(lang, perform(&Model::settings_screen, SettingsPage::language))
								.buttonStyle(PanelButton{160});
						};
						link("Notes and images", Panel::notebook);
						link("Stash searches and commands",
							m.primary.panel == Panel::commands ? Panel::commands : Panel::stash);
						HStack({.spacing = 6})
						{
							Button("Keyboard shortcuts", perform(&Model::settings_screen, SettingsPage::shortcuts))
								.buttonStyle(PanelButton{162});
							Button(p.tips ? "Tips: on" : "Tips: off", perform(&Model::toggle_setting, Setting::tips))
								.buttonStyle(PanelButton{96});
						};
						page("Trade offers", SettingsPage::offers);
						if (!m.interests.keys.empty())
						{
							Button("Stop all live searches", perform(&Model::stop_alerts))
								.buttonStyle(PanelButton{264});
						}
					};
				}
				if (current == SettingsPage::session)
				{
					SessionRecap{};
				}
				if (current == SettingsPage::offers)
				{
					OfferManager{};
				}
				if (current == SettingsPage::replies)
				{
					ReplyEditor{};
				}
				if (current == SettingsPage::window)
				{
					TradeWindowSettings{};
				}
				if (current == SettingsPage::language)
				{
					rows(languages,
						[&](auto lang, unsigned i)
						{
							std::string name(lang);
							name[0] -= 32;
							return Button(name, perform(&Model::set_language, i))
							    .buttonStyle(PanelButton{264, p.language == lang ? pale : ink});
						});
				}
				if (current == SettingsPage::shortcuts)
				{
					Shortcuts{};
				}
				if (current == SettingsPage::profiles && m.preferences.profiles)
				{
					ProfileBook{};
				}
				if (current == SettingsPage::warnings && m.preferences.warnings)
				{
					Warnings{};
				}
				if (current != SettingsPage::main && current != SettingsPage::session &&
					current != SettingsPage::offers && current != SettingsPage::replies &&
					current != SettingsPage::window && current != SettingsPage::warnings &&
					current != SettingsPage::shortcuts)
				{
					page("Back", SettingsPage::main);
				}
				rows(m.files.issues,
					[](auto& issue, unsigned)
					{
						return Group()
						{
							if (!issue.empty())
							{
								section(issue, 264, warning);
							}
						};
					});
			}
			.disabled(m.preferences.committing.has_value());
		}
	};
} // namespace retinue::poe2::companion::views
