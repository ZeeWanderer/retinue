module;
#include <optional>
#include <span>
#include <string>
#include <string_view>

module retinue.poe2.companion.overlay:default_filter_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct DefaultFilter : View
	{
		SearchOption option;
		auto body() const
		{
			auto& m = host().model();
			auto& settings = m.files.settings;
			auto& defaults =
				m.settings_page == SettingsPage::evaluate ? settings.evaluate_defaults : settings.market_defaults;
			auto& value = defaults.value(option);
			auto& id = option == SearchOption::status && value.empty() ? settings.status : value;
			auto choices = search_choices(option);
			std::string label = id == "onlineleague" ? "In Person (Online in League)" : id;
			for (auto choice : choices)
				if (choice.id == id) label = choice.label;
			bool expanded = m.preferences.choosing_default == option;
			if (expanded && m.preferences.committing) label = "Saving...";
			auto name = option == SearchOption::price  ? "Buyout Price" :
			            option == SearchOption::listed ? "Listed" :
			                                             "Status";
			return VStack({.spacing = 3})
			{
				Button(perform(&Model::pick_default, option))
				{
					HStack()
					{
						section(name, 78, pale);
						section(label, 162);
						chevron(expanded).width(16);
					}
					.frame({.width = 264, .height = 28});
				}
				.buttonStyle(DropDownStyle{});
				if (expanded)
				{
					rows(choices,
						[&](SearchChoice choice, unsigned)
						{
							return Button(std::string(choice.label),
								perform(&Model::choose_default, option, std::string(choice.id)))
							    .buttonStyle(PanelButton{264, choice.id == id ? selected : ink});
						});
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
