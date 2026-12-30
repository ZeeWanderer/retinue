module;
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:waystone_modifiers_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :warning_row_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct WaystoneModifiers : View
	{
		auto body() const
		{
			auto& m = host().model();
			auto& item = *windowState().trade_view.item;
			auto lines = warning_lines(item);
			VStack()
			{
				ForEach(lines, \.index,
					[&](auto& line)
					{
						auto& row = item.modifiers[line.index];
						std::string details;
						if (row.tier) details = "Tier " + std::to_string(row.tier) + "   /   ";
						if (!line.ranges.empty()) details += "Range: " + line.ranges + "   /   ";
						return Group()
						{
							if (line.editable)
							{
								WarningRow{.family = row.warning,
									.label = line.label,
									.roll = row.warning_roll,
									.index = line.index,
									.details = details,
									.matched = m.files.settings.warning(row).value_or(false)};
							}
							else if (item.ranking == "loading")
							{
								caption(line.label, blue, 14.4, fonts::smallCaps)
									.multiline()
									.width(356)
									.padding(Edge::vertical, 2);
							}
							else
							{
								HStack()
								{
									caption(line.label, blue, 14.4, fonts::smallCaps).multiline().width(300);
									caption("Unchecked", dim, 11).width(88);
								}
								.padding(Edge::vertical, 2);
							}
						};
					});
			}
			.width(400);
		}
	};
} // namespace retinue::poe2::companion::views
