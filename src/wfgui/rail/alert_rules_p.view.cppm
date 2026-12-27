module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:alert_rules_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct AlertRules : View
	{
		double width;
		static auto select(AlertField field, unsigned index, std::string name, std::string const& value, double width)
		{
			auto w = app();
			auto title = alert_label(field, value);
			return Button([w, field, index](Rect anchor) { w->open_alert(anchor, field, index); })
			{
				HStack({.spacing = 2})
				{
					label(title, 12.5).width(width - 19);
					icon("ui/chevron-down", 10);
				}
				.frame({.width = width, .height = 24});
			}
			.buttonStyle(Tint{tile, 4}).focused(w->alertButton, AlertInvoker{field, index}).help(name + ": " + title);
		}

		auto body() const
		{
			auto w = app();
			auto& rows = w->rule_rows();
			auto indices = std::views::iota(0u, unsigned(rows.size()));
			auto extra = (width - 315) / 4;
			auto row = [w, extra](unsigned i)
			{
				auto& list = w->rule_rows();
				auto& rule = list[i];
				return HStack({.spacing = 3})
				{
					select(AlertField::tier, i, "Tier", rule.type, 54 + extra);
					select(AlertField::mission, i, "Mission", rule.mode, 82 + extra);
					select(AlertField::location, i, "Location", rule.location, 76 + extra);
					select(AlertField::path, i, "Difficulty", rule.steel_path, 69 + extra);
					ZStack()
					{
						if (list.size() > 1)
						{
							tool("market/wfgui-trash", "Delete rule", [w, i] { w->remove_rule(i); }, 21);
						}
					}
					.frame({.width = 21, .height = 24});
				};
			};
			return VStack({.spacing = 4})
			{
				ForEach(indices, [](unsigned i) { return i; }, row);
				HStack({.spacing = 6})
				{
					if (rows.size() < 512)
					{
						Button("Add rule", [w] { w->add_rule(); }).buttonStyle(Pill{86, false, 24});
					}
					if (w->rules())
					{
						Button("Cancel", [w] { w->rules.set({}); }).buttonStyle(Pill{76, false, 24});
						Button("Apply", [w] { w->apply_rules(); }).buttonStyle(Pill{76, true, 24});
					}
				};
			}
			.width(width).allowsHitTesting(!w->policy_busy() && w->policy->error.empty());
		}
	};
} // namespace retinue::wfgui::views
