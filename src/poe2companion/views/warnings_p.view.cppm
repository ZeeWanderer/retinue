module;
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:warnings_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :warning_row_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Warnings : View
	{
		auto body() const
		{
			auto& editor = host().model->preferences;
			auto& draft = *editor.warnings;
			auto count = std::ranges::count(draft.rows, true, &WarningDraft::Row::enabled);
			auto other = draft.rows.size() > hazards.size();
			return VStack({.spacing = 6})
			{
				section("Waystone warnings  /  " + std::to_string(count) + " enabled", 376, gold, 14);
				HStack({.spacing = 4})
				{
					ui::Picker(host().model.project<&Model::preferences, &PreferenceEditor::warning_group>(),
						selectPreference(&Model::warning_group))
					{
						ForEachIndex(
							hazard_groups.size(), [](auto i) { return Text(hazard_groups[i]).tag(unsigned(i)); });
						if (other)
						{
							Text("Other").tag(unsigned(hazard_groups.size()));
						}
					}
					.pickerStyle(PanelTab{other ? 72 : 91});
				};
				rows(draft.rows,
					[&](auto& row, unsigned i)
					{
						return Group()
						{
							if (editor.warning_group == row.group)
							{
								WarningRow{.family = row.family, .label = row.label, .draftIndex = i};
							}
						};
					});
				rule(376);
				HStack({.spacing = 4})
				{
					Button("Add suggested", perform(&Model::suggested_warnings)).buttonStyle(PanelButton{112});
					Button("Clear all", perform(&Model::clear_warnings)).buttonStyle(PanelButton{84});
					Button("Cancel", perform(&Model::settings_screen, SettingsPage::main)).buttonStyle(PanelButton{84});
					Button(editor.committing ? "Saving..." : "Save", perform(&Model::save_warnings))
						.buttonStyle(PanelButton{84, gold});
				};
			};
		}
	};
} // namespace retinue::poe2::companion::views
