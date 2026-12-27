module;
#include <algorithm>
#include <format>
#include <functional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:stat_group_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct StatGroup : View
	{
		static auto row(Trade const& trade, trade::Filter const& filter, unsigned index)
		{
			auto* fact = trade.definition(filter.id);
			auto label = fact && !fact->label.empty() ? fact->label : filter.id;
			auto source = fact ? fact->group : filter.id.substr(0, filter.id.find('.'));
			std::string value = filter.option;
			if (fact)
			{
				auto option = std::ranges::find(fact->options, filter.option, &trade::Option::id);
				if (option != fact->options.end()) value = option->label;
			}
			return HStack({.spacing = 6})
			{
				Button(perform(&Model::toggle_stat, index))
				{
					HStack({.spacing = 6})
					{
						RoundedRectangle{.cornerRadius = 2}
							.fill(filter.disabled ? stone : pale)
							.frame({.width = 12, .height = 12})
							.border(edge, {.cornerRadius = 2});
						VStack({.alignment = HorizontalAlignment::leading})
						{
							Text(source).font({.size = 11, .family = 3}).foregroundStyle(dim);
							Text(label)
								.font({.size = 13, .family = 3})
								.foregroundStyle(filter.disabled ? dim : ink)
								.multiline();
						}
						.frame({.width = 216, .alignment = Alignment::leading});
					};
				}
				.buttonStyle(RowButton{});
				if (!value.empty())
				{
					Button(value, perform(&Model::pick_stat_option, index)).buttonStyle(PanelButton{120});
				}
				else if (!fact || fact->numeric)
				{
					limits(market_min + 2 * index, filter.bounds);
				}
				else
				{
					Spacer().width(120);
				}
				Button(perform(&Model::remove_stat, index))
				{
					caption("X", dim).frame({.width = 34, .height = 26});
				}
				.buttonStyle(RowButton{});
			}
			.frame({.width = 400, .alignment = Alignment::leading});
		}

		static auto header(trade::Group const& group, unsigned index, unsigned count)
		{
			auto name = group.mode;
			if (!name.empty() && name.front() >= 'a' && name.front() <= 'z') name.front() -= 'a' - 'A';
			return HStack({.spacing = 5})
			{
				Button("<", perform(&Model::select_group, index ? index - 1 : count - 1)).buttonStyle(PanelButton{26});
				caption(std::format("{}/{}", index + 1, count), ink).width(50);
				Button(">", perform(&Model::select_group, (index + 1) % count)).buttonStyle(PanelButton{26});
				dropdown(std::move(name), Picker::group_mode, 124, 28);
				if (group.mode == "count")
				{
					limits(count_min, group.count);
				}
				else if (group.mode == "mercenary")
				{
					input(count_min, 120, amount(group.count.min), "Min");
				}
				else
				{
					Spacer().width(120);
				}
				Button(perform(&Model::remove_group))
				{
					caption("X", dim).frame({.width = 28, .height = 26});
				}
				.buttonStyle(RowButton{});
			};
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			auto& groups = t.draft.groups;
			auto index = t.active_group;
			auto key = [&](unsigned i)
			{
				return std::hash<std::string>{}(groups[index].filters[i].id);
			};
			return VStack({.spacing = 8})
			{
				HStack({.spacing = 6})
				{
					market_control(
						Button("+ Add stat", perform(&Model::pick, Picker::stat)).buttonStyle(PanelButton{110}),
						stat_button);
					if (!groups.empty() && groups.size() < 32 && t.stat_count() < 160)
					{
						market_control(
							Button("+ Group", perform(&Model::add_group)).buttonStyle(PanelButton{90}), group_button);
					}
					Spacer();
					Button("New search", perform(&Model::new_search)).buttonStyle(PanelButton{94});
					Button("Saved", perform(&Model::saved_searches)).buttonStyle(PanelButton{72});
				}
				.width(400);
				if (index < groups.size())
				{
					header(groups[index], index, groups.size());
					VStack({.spacing = 8})
					{
						ForEach(indices(groups[index].filters.size()), key,
							[&](unsigned i) { return row(t, groups[index].filters[i], i); });
					}
					.id(index);
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
