module;
#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:profiles_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ProfileBook : View
	{
		auto body() const
		{
			auto& editor = host().model->preferences;
			auto& book = *editor.profiles;
			auto& rule = book.rules[editor.rule];
			auto type = [&](unsigned index)
			{
				auto name = sections[index];
				bool on = std::ranges::contains(rule.types, name);
				return Button(name, perform(&Model::include_section, index))
				    .buttonStyle(PanelButton{128, on ? selected : dim});
			};
			return VStack({.spacing = 8})
			{
				section("Evaluation profiles", 424, gold, 14);
				HStack({.spacing = 10, .alignment = VerticalAlignment::top})
				{
					VStack({.spacing = 4})
					{
						rows(book.rules,
							[&](auto& row, unsigned i)
							{
								return Button(row.name, perform(&Model::select_profile, i))
								    .buttonStyle(PanelButton{150, i == editor.rule ? gold : ink});
							});
						HStack({.spacing = 4})
						{
							Button("Up", perform(&Model::move_profile, true)).buttonStyle(PanelButton{73});
							Button("Down", perform(&Model::move_profile, false)).buttonStyle(PanelButton{73});
						};
						if (book.rules.size() < 12)
						{
							Button("Add profile", perform(&Model::add_profile)).buttonStyle(PanelButton{150, selected});
						}
						if (rule.custom())
						{
							Button("Delete profile", perform(&Model::remove_profile))
								.buttonStyle(PanelButton{150, warning});
						}
					};
					VStack({.spacing = 4})
					{
						if (rule.custom())
						{
							input(profile_name, 264, rule.name, "Name");
							HStack({.spacing = 4})
							{
								section("Range (%)", 104);
								input(profile_low, 76, std::to_string(rule.lower));
								input(profile_high, 76, std::to_string(rule.upper));
							};
						}
						else
						{
							section(rule.name, 264, pale, 14);
						}
						rows(category_names,
							[&](auto label, unsigned i)
							{
								bool on = rule.applies[i];
								bool active = book.defaults[i] == rule.key && on;
								return HStack({.spacing = 4})
								{
									Button(std::string(on ? "On   " : "Off   ") + label,
										perform(&Model::include_category, i))
										.buttonStyle(PanelButton{158, on ? selected : dim});
									Button(active ? "Default" : "Set default", perform(&Model::default_for, i))
										.buttonStyle(PanelButton{102, active ? gold : ink});
								};
							});
						if (rule.custom())
						{
							Button(rule.copy ? "Keep selected modifiers" : "Select by modifier type",
								perform(&Model::copy_active))
								.buttonStyle(PanelButton{264, pale});
							if (!rule.copy)
							{
								ForEach(indices(sections.size() / 2), std::identity{},
									[&](unsigned i)
									{
										return HStack({.spacing = 8})
										{
											type(i * 2);
											type(i * 2 + 1);
										};
									});
							}
						}
					};
				};
				HStack({.spacing = 8})
				{
					Button(book.show_hidden ? "Show Hidden Mods: On" : "Show Hidden Mods: Off",
						perform(&Model::reveal_merged))
						.buttonStyle(PanelButton{264})
						.help("Show hidden modifiers by default without selecting them");
					Button(editor.committing ? "Saving..." : "Save profiles", perform(&Model::save_profiles))
						.buttonStyle(PanelButton{152, selected});
				};
			};
		}
	};
} // namespace retinue::poe2::companion::views
