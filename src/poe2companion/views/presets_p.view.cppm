module;
#include <algorithm>
#include <array>
#include <optional>
#include <vector>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:presets_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :entry_order_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Presets : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& presets = m.files.settings.presets;
			bool stash = m.primary.panel == Panel::stash;
			return VStack({.spacing = 6})
			{
				HStack({.spacing = 6})
				{
					Button("Stash searches", perform(&Model::open, Panel::stash))
						.buttonStyle(PanelButton{253, stash ? pale : ink});
					Button("Commands", perform(&Model::open, Panel::commands))
						.buttonStyle(PanelButton{253, stash ? ink : pale});
				};
				if (m.preset)
				{
					auto index = m.preset->index;
					auto existing = index < presets.size();
					auto value = existing ? presets[index] : Settings::Preset{};
					auto key = m.preset->key;
					input(command_name, 512, value.name, "Name")
						.focused(m.utility_focus, command_name)
						.onSubmit([focus = m.utility_focus] { focus.set(command); });
					input(command, 512, value.value, stash ? "Search text" : "Chat command")
						.focused(m.utility_focus, command)
						.onSubmit(perform(&Model::save_preset, false));
					HStack({.spacing = 4})
					{
						Button("No shortcut", perform(&Model::bind_preset, 0u))
							.buttonStyle(PanelButton{92, key ? ink : gold});
						rows(function_keys,
							[&](unsigned n, unsigned)
							{
								return Button("F" + std::to_string(n), perform(&Model::bind_preset, n))
								    .buttonStyle(PanelButton{56, key == n ? gold : ink});
							});
					};
					EntryMoves{.list = EntryList::presets};
					HStack({.spacing = 6})
					{
						if (existing)
						{
							Button(m.preset->confirm_remove ? "Confirm delete" : "Delete",
								perform(&Model::save_preset, true))
								.buttonStyle(PanelButton{136, warning});
						}
						Button("Cancel", perform(&Model::cancel_preset)).buttonStyle(PanelButton{112});
						Button(m.preset->saving ? "Saving..." : "Save", perform(&Model::save_preset, false))
							.buttonStyle(PanelButton{112, selected});
					};
				}
				else
				{
					auto key = stash ? Shortcut::stash : Shortcut::commands;
					auto option = stash ? Setting::stash_wheel : Setting::command_wheel;
					Button(key_name(m.files.settings.keys[unsigned(key)]) +
							   (m.wheel_enabled(key) ? " wheel: on" : " wheel: off"),
						perform(&Model::toggle_setting, option))
						.buttonStyle(PanelButton{512});
					rows(presets,
						[&](auto& p, unsigned i)
						{
							return Group()
							{
								if (p.stash == stash)
								{
									HStack()
									{
										section(p.name, 266, ink, 14);
										section(p.key ? "F" + std::to_string(p.key) : "", 86, pale);
										Button("Edit", perform(&Model::edit_preset, i)).buttonStyle(PanelButton{80});
										Button("Copy", perform(&Model::copy_preset, i)).buttonStyle(PanelButton{80});
									}
									.background({0xff1d1b16});
								}
							};
						});
					if (std::ranges::count(presets, stash, &Settings::Preset::stash) < (stash ? 10 : 6))
					{
						Button(stash ? "Add search" : "Add command",
							perform(&Model::edit_preset, unsigned(presets.size())))
							.buttonStyle(PanelButton{512, selected});
					}
				}
			}
			.disabled(m.preset && m.preset->saving);
		}
	};
} // namespace retinue::poe2::companion::views
