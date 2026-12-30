module;
#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:shortcuts_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Shortcuts : View
	{
		static std::string conflicts(Model const& m, decltype(Settings::keys) const& draft)
		{
			std::string unavailable;
			for (auto& [id, chord] : m.conflicts)
			{
				if (id < draft.size() && draft[id] != chord) continue;
				if (!unavailable.empty()) unavailable += ", ";
				unavailable += key_name(chord);
			}
			return unavailable;
		}

		auto body() const
		{
			auto& m = host().model();
			auto& draft = m.preferences.keys ? *m.preferences.keys : m.files.settings.keys;
			auto unavailable = conflicts(m, draft);
			VStack({.spacing = 4})
			{
				if (!unavailable.empty())
				{
					caption("Unavailable: " + unavailable, warning).minimumScaleFactor(.8).width(264).clipped();
				}
				HStack()
				{
					section("Settings", 136);
					caption("F9", dim).width(128);
				};
				ForEach(draft, byPosition)
				{
					key, i in
					bool active = m.preferences.listening == i;
					HStack()
					{
						section(shortcut_titles[i], 136);
						Button(active ? "Press a key..." : key_name(key), perform(&Model::listen, i))
							.buttonStyle(PanelButton{128, active ? gold : pale});
					};
				};
				HStack({.spacing = 6})
				{
					Button("Defaults", perform(&Model::restore_keys)).buttonStyle(PanelButton{90});
					Button("Cancel", perform(&Model::settings_screen, SettingsPage::main)).buttonStyle(PanelButton{80});
					Button(m.preferences.committing ? "Saving..." : "Save", perform(&Model::save_keys))
						.buttonStyle(PanelButton{82, selected});
				};
			}
			.disabled(m.preferences.committing.has_value());
		}
	};
} // namespace retinue::poe2::companion::views
