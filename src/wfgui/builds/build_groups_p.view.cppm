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

module retinue.wfgui.app:build_groups_p;
import :model;
import :style_p;
import :member_p;
import :build_options_p;
import :build_plan_p;
import :build_statistics_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildGroups : View
	{
		double width;

		auto body() const
		{
			auto w = app();
			auto m = &w->planner;
			auto active = m->group();
			auto list = w->groups->value;
			auto catalog = w->arsenal->value;
			BuildItem item;
			auto page = m->page();
			auto plan = m->plan();
			bool planned = m->fit() != nullptr;
			if (active)
			{
				item.id = active->info.definition;
				item.name = item.id.substr(item.id.find_last_of('/') + 1);
				if (catalog)
				{
					auto it = std::ranges::find(catalog->items, item.id, &service::Arsenal::Item::id);
					if (it != catalog->items.end()) item = {it->id, it->name, it->category, it->owned};
				}
			}
			auto hash = [](auto const& row)
			{
				return std::hash<std::string>{}(row.id);
			};
			auto stats = m->role();
			return VStack({.spacing = 10})
			{
				if (!active)
				{
					label("Build groups", 19).frame({.width = width, .alignment = Alignment::leading});
					if (!list)
					{
						label(w->groups->error.empty() ? "Loading groups..." : std::string(w->groups->error), 14, muted)
							.multiline()
							.width(width);
					}
					else if (list->groups.empty())
					{
						label("No saved groups", 15, muted).padding({.top = 18});
					}
					else
					{
						ForEach(list->groups, hash,
							[m, width = width, catalog](auto const& row)
							{
								auto title = row.definition.substr(row.definition.find_last_of('/') + 1);
								if (catalog)
								{
									auto it =
										std::ranges::find(catalog->items, row.definition, &service::Arsenal::Item::id);
									if (it != catalog->items.end()) title = it->name;
								}
								return Button([m, id = row.id] { m->open(id); })
								{
									HStack({.spacing = 8})
									{
										VStack({.spacing = 4})
										{
											label(row.name, 16)
												.frame({.width = width - 130, .alignment = Alignment::leading});
											label(title, 13, muted)
												.frame({.width = width - 130, .alignment = Alignment::leading});
										};
										label(std::format("{} {}", row.members, row.members == 1 ? "build" : "builds"),
											14, gold)
											.width(94);
									}
									.frame({.width = width, .height = 56});
								}
								.buttonStyle(Tint{tile});
							});
					}
					HFlow({.spacing = 8, .lineSpacing = 8})
					{
						Button("Browse equipment", [m] { m->show(PlannerTab::equipment); })
							.buttonStyle(Pill{164, true});
						Button("Discover builds", [m] { m->show(PlannerTab::discover); }).buttonStyle(Pill{146});
					}
					.width(width);
				}
				else if (m->show_options())
				{
					BuildSettings{.width = width};
				}
				else
				{
					HStack({.spacing = 6})
					{
						Button("Back", [m] { m->back(); }).buttonStyle(Pill{76});
						label(active->info.name, 18).width(width - 210);
						Button("Rename", [m] { m->edit(service::BuildEdit::rename); }).buttonStyle(Pill{84});
						tool("market/wfgui-trash", "Delete group", [m] { m->edit(service::BuildEdit::erase); });
					};
					label(item.name, 16, gold).width(width);
					if (active->baseline.empty())
					{
						label("Choose a baseline in Equipment to calculate Forma.", 14, muted).multiline().width(width);
					}
					else
					{
						label(std::format("Saved baseline: {}   /   Capacity {}",
								  copy_label(active->baseline, m->baseline_name()), active->capacity),
							14, muted)
							.multiline()
							.width(width)
							.help(active->baseline);
					}
					HFlow({.spacing = 6, .lineSpacing = 6})
					{
						Button("Choose config", [m, item] { m->browse(PlannerTab::equipment, item); })
							.buttonStyle(Pill{132});
						Button("Find builds", [m, item] { m->browse(PlannerTab::discover, item); })
							.buttonStyle(Pill{116});
						Button("Options",
							[m]
							{
								m->options.set(m->group()->options);
								m->show_options.set(true);
							})
							.buttonStyle(Pill{90});
						if (!active->baseline.empty() && !active->members.empty())
						{
							Button("Forma plan", [m] { m->calculate(); })
								.buttonStyle(Pill{112, true})
								.allowsHitTesting(!m->busy())
								.inspectionID<"build.calculate">();
						}
					}
					.width(width);
					if (!m->plan_issue().empty())
					{
						label(m->plan_issue(), 14, gold).multiline().width(width);
					}
					if (plan)
					{
						BuildPlan{.width = width};
					}
					if (active->members.empty())
					{
						label("No saved builds", 14, muted);
					}
					ForEach(active->members, hash,
						[m, width = width](SavedMember const& row)
						{
							return HStack({.spacing = 6})
							{
								Button(row.name, [m, id = row.id] { m->select(id); })
									.buttonStyle(Pill{width - 40, m->selected() == row.id});
								tool("market/wfgui-trash", "Remove build",
									[m, id = row.id] { m->edit(service::BuildEdit::remove_member, id); });
							};
						});
					if (!m->selected().empty() && (stats || planned))
					{
						HStack({.spacing = 6})
						{
							Button("Current", [m] { m->display(MemberPage::current); })
								.buttonStyle(Pill{106, page == MemberPage::current})
								.inspectionID<"build.current">();
							if (planned)
							{
								Button("Planned", [m] { m->display(MemberPage::planned); })
									.buttonStyle(Pill{106, page == MemberPage::planned})
									.inspectionID<"build.planned">();
							}
							if (stats)
							{
								Button("Stats", [m] { m->display(MemberPage::statistics); })
									.buttonStyle(Pill{92, page == MemberPage::statistics});
							}
						};
					}
					if (page == MemberPage::statistics && stats)
					{
						BuildStatistics{.width = width, .weapon = *stats != service::ReadStats::Role::frame};
					}
					else
					{
						ForEach(active->members, hash,
							[m, width = width, active, plan, page, planned](SavedMember const& row)
							{
								return Group()
								{
									if (m->selected() == row.id)
									{
										Member{.entry = row,
											.slots = planned && page == MemberPage::planned ? m->target_slots() :
											                                                  active->slots,
											.width = width,
											.plan = planned && page == MemberPage::planned ? plan : nullptr,
											.titled = false};
									}
								};
							});
					}
				}
			};
		}
	};
} // namespace retinue::wfgui::views
