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

module retinue.wfgui.app:build_equipment_p;
import :model;
import :style_p;
import :member_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildEquipment : View
	{
		double width;
		auto body() const
		{
			auto w = app();
			auto m = &w->planner;
			auto data = m->configs();
			auto gear = m->gear();
			auto item = m->equipment.item();
			auto list = w->groups->value;
			return VStack({.spacing = 10})
			{
				HStack({.spacing = 8})
				{
					Button(gear ? "Copies" : "Equipment", [m] { m->back(); }).buttonStyle(Pill{108});
					label(item.name, 18, gold).width(width - 228);
					Button("Discover", [m, item] { m->browse(PlannerTab::discover, item); }).buttonStyle(Pill{104});
				};
				if (gear)
				{
					label(std::format("{}   /   {} Forma   /   Capacity {}", copy_label(gear->gear.id, gear->gear.name),
							  gear->gear.forma, gear->capacity * ((gear->gear.features & 1) ? 2 : 1)),
						14, muted)
						.multiline()
						.width(width)
						.help(gear->gear.id);
					if (list)
					{
						HFlow({.spacing = 8, .lineSpacing = 8})
						{
							if (m->config())
							{
								Button("Add to group", [m, list] { m->add(*list); }).buttonStyle(Pill{136, true});
							}
							Button("Set baseline", [m, list] { m->add(*list, true); }).buttonStyle(Pill{136});
						}
						.width(width);
					}
					if (m->config())
					{
						Member{.entry = *m->config(), .slots = gear->slots, .width = width};
					}
					else
					{
						label("No saved configurations. This copy can still be used as a baseline.", 14, muted)
							.multiline()
							.width(width);
					}
				}
				else
				{
					Button("New group", [m] { m->edit(service::BuildEdit::create); }).buttonStyle(Pill{128, true});
					if (!item.owned)
					{
						label(w->arsenal->value && w->arsenal->value->equipment_observed ?
								  "No owned copies of this equipment" :
								  "Equipment has not been observed yet",
							14, muted)
							.multiline()
							.width(width);
					}
					else if (data)
					{
						if (data->rows.empty())
						{
							label("No recorded copies", 14, muted);
						}
						if (data->total > ConfigPage::limit)
						{
							HStack({.spacing = 8})
							{
								if (data->offset)
								{
									Button("Previous", [m, data] { m->load_configs(data->offset - ConfigPage::limit); })
										.buttonStyle(Pill{90});
								}
								label(std::format("{}-{} of {}", data->offset + 1, data->offset + data->rows.size(),
										  data->total),
									14, muted);
								if (data->offset + data->rows.size() < data->total)
								{
									Button("Next", [m, data] { m->load_configs(data->offset + ConfigPage::limit); })
										.buttonStyle(Pill{76});
								}
							};
						}
						ForEach(
							data->rows, [](Config const& c)
							{ return std::hash<std::string>{}(c.key.instance) ^ c.key.snapshot.value_or(32); },
							[m, width = width](Config const& c)
							{
								return Button([m, c] { m->load_gear(c); })
								{
									HStack({.spacing = 6})
									{
										VStack({.spacing = 4})
										{
											label(copy_label(c.key.instance, c.custom_name), 13, muted)
												.multiline()
												.width(width - 108);
											label(c.name, 15).width(width - 108);
										};
										label(c.key.snapshot ? std::format("{} mods", c.mods) : "Baseline", 13, muted)
											.width(72);
									}
									.frame({.width = width}).padding({.top = 8, .bottom = 8});
								}
								.buttonStyle(Tint{tile}).help(c.key.instance);
							});
					}
					if (item.owned && !m->busy())
					{
						Button("Refresh copies", [m] { m->load_configs(); }).buttonStyle(Pill{148});
					}
				}
			};
		}
	};
} // namespace retinue::wfgui::views
