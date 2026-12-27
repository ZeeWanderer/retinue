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

module retinue.wfgui.app:build_discover_p;
import :model;
import :style_p;
import :member_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildDiscover : View
	{
		double width;
		auto body() const
		{
			auto w = app();
			auto m = &w->planner;
			auto page = m->results();
			auto detail = m->preview();
			auto list = w->groups->value;
			auto item = m->discover.item();
			bool all = m->all_equipment();
			auto catalog = w->arsenal->value;
			using Order = PlanModel::Order;
			using Scope = PlanModel::Scope;
			using Session = PlanModel::Session;
			auto sort = [m](Order value)
			{
				m->order.set(value);
				m->search();
			};
			return VStack({.spacing = 10})
			{
				HStack({.spacing = 8})
				{
					Button(detail && page ? "Results" : "Equipment", [m] { m->back(); }).buttonStyle(Pill{110});
					label(all && !detail ? "Account builds" : item.name, 18, gold).width(width - 118);
				};
				if (detail)
				{
					label(std::format("{}   /   {} Forma   /   Score {}", detail->build.rows.front().author,
							  detail->build.rows.front().forma, detail->build.rows.front().score),
						14, muted)
						.width(width);
					HFlow({.spacing = 6, .lineSpacing = 6})
					{
						if (list)
						{
							Button("Add to group", [m, list] { m->add(*list); }).buttonStyle(Pill{140, true});
						}
						Button("Open Overframe", [w, id = detail->build.rows.front().id]
							{ w->website = std::format("https://overframe.gg/build/{}/", id); })
							.buttonStyle(Pill{152});
					}
					.width(width);
					Member{.entry = detail->member, .slots = {}, .width = width};
				}
				else
				{
					HFlow({.spacing = 6, .lineSpacing = 6})
					{
						if (!all)
						{
							Button("Public", [m] { m->use_source(Scope::everyone); })
								.buttonStyle(Pill{82, m->scope() == Scope::everyone, 26});
						}
						if (m->connecting() == Session::sign_in)
						{
							Button("Cancel sign-in", [m] { m->stop_login(); }).buttonStyle(Pill{130, false, 26});
						}
						else if (m->connecting())
						{
							label(m->connecting() == Session::status ? "Checking Overframe..." : "Signing out...", 14,
								muted);
						}
						else if (m->profile->account)
						{
							Button("My favorites", [m] { m->use_source(Scope::favorites); })
								.buttonStyle(Pill{118, m->scope() == Scope::favorites, 26});
							Button("My builds", [m] { m->use_source(Scope::mine); })
								.buttonStyle(Pill{104, m->scope() == Scope::mine, 26});
							label(m->profile->name, 14, gold).width(130);
							Button("Sign out", [m] { m->connect(Session::sign_out); }).buttonStyle(Pill{92, false, 26});
						}
						else
						{
							Button("Sign in to Overframe", [m] { m->connect(Session::sign_in); })
								.buttonStyle(Pill{192, false, 26});
						}
					}
					.width(width);
					if (!m->account_error().empty())
					{
						label(m->account_error(), 14, red).multiline().width(width);
						Button("Check account", [m] { m->connect(Session::status); }).buttonStyle(Pill{146});
					}
					if (!all || m->profile->account)
					{
						HStack({.spacing = 6})
						{
							label("Title", 14, muted).width(48);
							field(m->title.binding(), width - 156).onSubmit([m] { m->search(); });
							Button("Search", [m] { m->search(); }).buttonStyle(Pill{96, true});
						};
						HFlow({.spacing = 6, .lineSpacing = 6})
						{
							Picker(m->order.project(), sort)
							{
								Text("Score").tag(Order::score);
								Text("Updated").tag(Order::updated);
								Text("Newest").tag(Order::newest);
								Text("Least Forma").tag(Order::least_forma);
								Text("Most Forma").tag(Order::most_forma);
							}
							.pickerStyle(Pill{.height = 26});
						}
						.width(width);
					}
					if (page && page->list.rows.empty())
					{
						label("No builds found", 14, muted);
					}
					else if (page)
					{
						HStack({.spacing = 8})
						{
							if (page->query.offset)
							{
								Button("Previous", [m, page] { m->load_page(page->query.offset - page->query.limit); })
									.buttonStyle(Pill{88});
							}
							label(std::format("{}-{} of {}", page->query.offset + 1,
									  page->query.offset + page->list.rows.size(), page->list.total),
								14, muted);
							if (page->query.offset + page->list.rows.size() < page->list.total)
							{
								Button("Next", [m, page] { m->load_page(page->query.offset + page->query.limit); })
									.buttonStyle(Pill{74});
							}
						};
						ForEach(page->list.rows,
							[m, all, catalog, width = width, newest = page->query.order == Order::newest](
								auto const& row)
							{
								auto date = (newest ? row.created : row.updated).substr(0, 10);
								auto subtitle = row.author + "   " + date;
								if (all)
								{
									auto name = row.definition;
									if (catalog)
									{
										auto gear = std::ranges::find(
											catalog->items, row.definition, &service::Arsenal::Item::id);
										if (gear != catalog->items.end()) name = gear->name;
									}
									subtitle = name + "   /   " + subtitle;
								}
								return Button([m, id = row.id] { m->inspect(id); })
								{
									HStack({.spacing = 8})
									{
										VStack({.spacing = 4})
										{
											label(row.title, 15)
												.frame({.width = width - 134, .alignment = Alignment::leading});
											label(subtitle, 13, muted)
												.frame({.width = width - 134, .alignment = Alignment::leading});
										};
										VStack({.spacing = 4})
										{
											label(std::format("{} Forma", row.forma), 14, gold).width(98);
											label(std::format("Score {}", row.score), 13, muted).width(98);
										};
									}
									.frame({.width = width, .height = 56});
								}
								.buttonStyle(Tint{tile}).help(row.title);
							});
					}
				}
			};
		}
	};
} // namespace retinue::wfgui::views
