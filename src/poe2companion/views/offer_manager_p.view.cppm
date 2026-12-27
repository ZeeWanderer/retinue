module;
#include <algorithm>
#include <format>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:offer_manager_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :offer_details_p;
import :offer_sounds_p;
import :trade_history_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct OfferManager : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& s = m.files.settings;
			auto& w = s.inbox;
			auto settings = host().model.project();
			auto tab = [&](std::string title, unsigned index, unsigned count)
			{
				bool active = m.history ? index == 2 : index == unsigned(m.outgoing_tab);
				return Button(std::format("{} ({})", title, count), perform(&Model::offer_tab, index))
				    .buttonStyle(PanelButton{128, active ? pale : ink});
			};
			auto outgoing = std::ranges::count_if(m.offers, &InboxEntry::outgoing);
			auto page = [](std::string label, SettingsPage value)
			{
				return Button(std::move(label), perform(&Model::settings_screen, value)).buttonStyle(PanelButton{92});
			};
			return VStack({.spacing = 6})
			{
				HStack()
				{
					Button("Clear offers", perform(&Model::clear_offers, m.sequence))
						.buttonStyle(PanelButton{142})
						.help("Clear incoming and outgoing offers, keeping history")
						.disabled(m.offers.empty())
						.id(m.sequence);
					Toggle("Copy party command on Done",
						settings.project<&Model::files, &Workspace::settings, &Settings::inbox, &TradeWindow::party>(),
						perform(&Model::change_window, WindowEdit::party))
						.toggleStyle(PreferenceStyle{248});
				};
				HStack({.spacing = 3})
				{
					tab("Incoming", 0, m.offers.size() - outgoing);
					tab("Outgoing", 1, outgoing);
					tab("History", 2, m.completed.size() + m.dismissed.size());
				};
				if (m.history)
				{
					TradeHistory{};
				}
				else if (m.selected && *m.selected < m.offers.size())
				{
					auto id = m.offers[*m.selected].id;
					OfferDetails{.offer_id = id}.id(id);
				}
				else
				{
					caption("No offers").height(64);
				}
				HStack({.spacing = 4})
				{
					Toggle("Outgoing", settings.project<&Model::files, &Workspace::settings, &Settings::outgoing>(),
						perform(&Model::toggle_setting, Setting::outgoing))
						.toggleStyle(PreferenceStyle{193});
					Button(w.collapse ? "In combat: compact" : "In combat: full",
						perform(&Model::change_window, WindowEdit::collapse))
						.buttonStyle(PanelButton{193});
				};
				OfferSounds{};
				HStack({.spacing = 6})
				{
					page("Back", SettingsPage::main);
					Button(s.offers ? "Stop listening" : "Listen", perform(&Model::toggle_setting, Setting::offers))
						.buttonStyle(PanelButton{96});
					page("Replies", SettingsPage::replies);
					page("Window", SettingsPage::window);
				};
			};
		}
	};
} // namespace retinue::poe2::companion::views
