module;
#include <algorithm>
#include <array>
#include <cctype>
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

module retinue.wfgui.app:build_editor_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildEditor : View
	{
		double width;
		auto body() const
		{
			auto m = &app()->planner;
			auto d = m->draft();
			using enum service::BuildEdit;
			bool choosing = d->kind == put_member || d->kind == baseline;
			bool create_new = m->destination().empty();
			auto w = std::min(width, 510.);
			std::string action = create_new               ? "Create" :
			                     d->kind == erase         ? "Delete" :
			                     d->kind == remove_member ? "Remove" :
			                     d->kind == baseline      ? "Set baseline" :
			                     d->kind == put_member    ? "Add build" :
			                                                "Rename";
			return VStack({.spacing = 12})
			{
				label(d->title, 18).multiline().width(w);
				if (choosing)
				{
					ForEach(
						d->destinations, [](auto& g) { return std::hash<std::string>{}(g.id); },
						[m, w](auto& g)
						{
							return Button(
								std::format("{}   ({})", g.name, g.members), [m, id = g.id] { m->destination.set(id); })
							    .buttonStyle(Pill{w, m->destination() == g.id});
						});
					Button("New group", [m] { m->destination.set(""); }).buttonStyle(Pill{w, create_new});
				}
				if (create_new || d->kind == rename)
				{
					HStack({.spacing = 8})
					{
						label("Group name", 14, muted).width(92);
						field(m->name.binding(), w - 100);
					};
				}
				if (create_new && !d->baseline.empty() && d->kind != baseline)
				{
					Button(
						m->use_baseline() ? "Use selected copy as baseline: Yes" : "Use selected copy as baseline: No",
						[m] { m->use_baseline.set(!m->use_baseline()); })
						.buttonStyle(Pill{w, m->use_baseline()});
				}
				if (!create_new && d->kind == baseline)
				{
					label("Replaces the baseline without changing saved builds.", 14, muted).multiline().width(w);
				}
				if (m->superseded())
				{
					label("This group changed. Cancel to review the latest version.", 14, red).multiline().width(w);
				}
				HStack({.spacing = 8})
				{
					Button("Cancel", [m] { m->back(); }).buttonStyle(Pill{104});
					if (!m->superseded())
					{
						Button(action, [m] { m->submit(); }).buttonStyle(Pill{130, true});
					}
				};
			}
			.disabled(m->busy());
		}
	};
} // namespace retinue::wfgui::views
