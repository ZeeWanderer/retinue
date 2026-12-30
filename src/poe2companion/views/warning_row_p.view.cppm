module;
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:warning_row_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct WarningRow : View
	{
		std::string family, label;
		std::optional<double> roll{};
		std::optional<unsigned> index{};
		std::optional<unsigned> draftIndex{};
		std::string details{};
		bool matched{};

		std::pair<bool, Settings::Limit> rule(Model const& m) const
		{
			auto& rules = m.files.settings.warnings;
			if (draftIndex)
			{
				auto& row = m.preferences.warnings->rows[*draftIndex];
				return {row.enabled, row.limit};
			}
			if (auto found = rules.find(family); found != rules.end()) return {true, found->second};
			return {};
		}

		auto body() const
		{
			auto& m = host().model();
			auto [active, limit] = rule(m);
			auto threshold = limit.minimum ? limit.minimum : limit.maximum;
			std::string bound = !active       ? "Off" :
			                    limit.minimum ? ">= " + amount(threshold) :
			                    limit.maximum ? "<= " + amount(threshold) :
			                                    "Any";
			bool expanded = index ? m.inspection && m.inspection->row == *index : m.preferences.family == family;
			bool unchecked = index && active && threshold && !roll;
			auto hint = details + "Warning: " + bound + (unchecked ? "  /  Roll unavailable" : "");
			VStack({.spacing = 4})
			{
				if (index)
				{
					Button(perform(&Model::inspect_warning, *index))
					{
						ZStack()
						{
							HStack()
							{
								caption(label, matched ? warning : blue, 14.4, fonts::smallCaps)
									.multiline()
									.width(unchecked ? 276 : 356);
								if (unchecked)
								{
									caption("Unchecked", dim, 11).width(80);
								}
							};
							chevron(expanded).frame({.width = 380, .alignment = Alignment::trailing});
						}
						.width(400).padding(Edge::vertical, 2);
					}
					.buttonStyle(RowButton{expanded ? Color{0xff25241e} : Color{}}).help(hint);
				}
				else
				{
					HStack({.spacing = 4})
					{
						Button(perform(&Model::toggle_warning, *draftIndex))
						{
							HStack({.spacing = 6})
							{
								RoundedRectangle{.cornerRadius = 2}
									.fill(active ? pale : stone)
									.frame({.width = 12, .height = 12})
									.border(edge, {.cornerRadius = 2});
								section(label, 254, active ? ink : dim);
							}
							.padding(Edge::horizontal, 6);
						}
						.buttonStyle(RowButton{{0xff22201a}}).help(label);
						Button(perform(&Model::edit_warning, family))
						{
							HStack()
							{
								section(bound, 60, active ? gold : dim);
								chevron(expanded).width(16);
							}
							.padding(Edge::horizontal, 6);
						}
						.buttonStyle(RowButton{{0xff22201a}}).help("Edit threshold");
					};
				}
				if (expanded)
				{
					if (index)
					{
						caption(hint, ink).multiline().width(376);
					}
					HStack({.spacing = 4})
					{
						Button("Off", perform(&Model::set_warning, Threshold::off))
							.buttonStyle(PanelButton{54, !active ? gold : ink});
						Button("Any", perform(&Model::set_warning, Threshold::any))
							.buttonStyle(PanelButton{54, active && !threshold ? gold : ink});
						if (!index || roll)
						{
							input(index ? inspect_value : warning_value, 76, amount(threshold ? threshold : roll),
								"Value");
							Button("At least", perform(&Model::set_warning, Threshold::minimum))
								.buttonStyle(PanelButton{88, active && limit.minimum ? gold : ink});
							Button("At most", perform(&Model::set_warning, Threshold::maximum))
								.buttonStyle(PanelButton{88, active && limit.maximum ? gold : ink});
						}
					};
				}
			}
			.disabled(index ? m.inspection && m.inspection->saving : m.preferences.committing.has_value());
		}
	};
} // namespace retinue::poe2::companion::views
