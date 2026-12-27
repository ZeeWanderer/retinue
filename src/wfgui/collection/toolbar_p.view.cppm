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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:toolbar_p;
import :model;
import :style_p;
import :category_tabs_p;
import :search_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Toolbar : View
	{
		Page page;
		double width;
		bool operator==(Toolbar const&) const = default;

		auto sort_menu() const
		{
			auto w = app();
			auto m = &w->collection(page);
			auto& f = m->filter();
			auto ordering = f.ordering(page).label;
			paint::Path arrow;
			auto head = f.descending ? 15 : 1;
			auto tail = 16 - head;
			auto middle = f.descending ? 9 : 7;
			arrow.move(8, tail).line(8, head).move(2, middle).line(8, head).line(14, middle);
			return HStack({.spacing = 2})
			{
				Button([w, page = page](Rect anchor) { w->open_sort(page, anchor); })
				{
					HStack({.spacing = 6})
					{
						label(std::string(ordering)).width(121);
						icon("ui/chevron-down", 14);
					}
					.frame({.width = 154, .height = 32});
				}
				.buttonStyle(Tint{tile, 16}).focused(m->sortButton).inspectionID<"page.sort">().help("Sort by");
				Button([m] { m->edit([](Filter& f) { f.descending = !f.descending; }); })
				{
					Path{arrow}.stroke(ink, 2).frame({.width = 16, .height = 16}).frame({.width = 32, .height = 32});
				}
				.buttonStyle(Tint{.radius = 16}).help(f.descending ? "Descending" : "Ascending");
			};
		}

		auto tools() const
		{
			auto w = app();
			auto m = &w->collection(page);
			bool relics = page == Page::relics;
			auto count = m->active_filters(page);
			auto hint = count                 ? std::format("Filters ({} active)", count) :
			            page == Page::foundry ? "Filter Foundry" :
			                                    "Filters";
			auto filter = [w, m, page = page, count, hint]
			{
				return Button(
					[w, m, page](Rect box)
					{
						if (page == Page::relics) m->filters.set(!m->filters());
						else w->open_filters(page, box);
					})
				{
					icon("ui/filter", 20).frame({.width = 32, .height = 32});
				}
				.buttonStyle(Tint{count || m->filters() ? accent : tile, 16})
					.focused(m->filterButton)
					.inspectionID<"page.filter">()
					.help(hint);
			};
			return HStack({.spacing = 10})
			{
				if (page == Page::inventory)
				{
					sort_menu();
				}
				if (relics)
				{
					HStack({.spacing = 4})
					{
						icon("ui/fissure", 22);
						if (auto& data = w->relics->value; data && data->observed)
						{
							label(std::to_string(data->traces) + " traces", 13);
						}
						else
						{
							label("- traces", 13, muted);
						}
					}
					.width(112);
					Button("Owned",
						[m]
						{
							m->edit(
								[](Filter& f)
								{
									auto& owned = f.options[unsigned(Facet::owned)];
									if (owned == true) owned.reset();
									else owned = true;
								});
						})
						.buttonStyle(Pill{74, m->filter->options[unsigned(Facet::owned)] == true, 32})
						.help("Only show owned relics");
				}
				else
				{
					filter();
				}
				if (page == Page::foundry || relics)
				{
					tool(
						"ui/refresh", relics ? "Refresh relics" : "Refresh Foundry (Ctrl+R)", [w] { w->refresh(); },
						32);
				}
			};
		}

		auto relic_options() const
		{
			auto w = app();
			auto m = &w->collection(Page::relics);
			auto& f = m->filter();
			return VStack({.spacing = 8})
			{
				if (w->navigation->reward())
				{
					Button(w->navigation->reward()->name + "  x", [w] { w->drops(w->navigation->family()); })
						.buttonStyle(Pill{std::min(330., width), true, 26});
				}
				HStack({.spacing = 4})
				{
					label("Squad", 14, muted);
					ForEach(
						std::views::iota(1u, 5u), [](unsigned n) { return n; },
						[w](unsigned n)
						{
							return Button(std::to_string(n), [w, n] { w->squad_size.set(n); })
							    .buttonStyle(Pill{26, w->squad_size() == n, 26})
							    .help("Expected best reward from " + std::to_string(n) + (n == 1 ? " roll" : " rolls"));
						});
					Spacer();
					sort_menu();
					Button([m] { m->filters.set(!m->filters()); })
					{
						icon("ui/filter", 20).frame({.width = 32, .height = 32});
					}
					.buttonStyle(
						Tint{m->filters() || m->active_filters(Page::relics) || f.tier || f.favorites_first ? accent :
																											  tile,
							16})
						.inspectionID<"page.filter">()
						.help("Refinement and filters");
				}
				.width(width);
				if (m->filters())
				{
					HStack({.spacing = 4})
					{
						ForEach(
							facets(Page::relics, 0), [](Facet facet) { return unsigned(facet); },
							[m, width = width](Facet facet)
							{
								auto option = m->filter->options[unsigned(facet)];
								bool off = option == false;
								auto name = facet == Facet::owned     ? (off ? "Not owned" : "Owned") :
								            facet == Facet::vaulted   ? (off ? "Unvaulted" : "Vaulted") :
								            facet == Facet::parts     ? (off ? "Need parts" : "All parts") :
								            facet == Facet::equipment ? (off ? "Need gear" : "All gear") :
								            facet == Facet::copies    ? (off ? "Under 10" : "10+ copies") :
								                                        (off ? "Not favorite" : "Favorite");
								auto help = facet == Facet::equipment ? "All items owned or mastered" :
								            facet == Facet::parts     ? "Enough copies of each part" :
								                                        name;
								return Button(name, [m, facet] { m->toggle(facet); })
								    .buttonStyle(Pill{std::min(94., (width - 20) / 6), option.has_value(), 26})
								    .help(help);
							});
					}
					.frame({.width = width, .alignment = Alignment::leading});
					HStack({.spacing = 4})
					{
						ForEach(
							std::views::iota(0u, unsigned(tiers.size())), [](unsigned i) { return i; },
							[m, chosen = f.tier, span = std::min(94., (width - 182) / 5)](unsigned i)
							{
								return Button(
									std::string(tiers[i]), [m, i] { m->edit([=](Filter& f) { f.tier = i; }); })
								    .buttonStyle(Pill{span, chosen == i, 26});
							});
						Button(
							"Faves first", [m] { m->edit([](Filter& f) { f.favorites_first = !f.favorites_first; }); })
							.buttonStyle(Pill{90, f.favorites_first, 26});
						Button("Reset",
							[m]
							{
								m->edit(
									[](Filter& f)
									{
										f.options = {};
										f.tier = 0;
										f.favorites_first = false;
									});
							})
							.buttonStyle(Pill{68});
					}
					.frame({.width = width, .alignment = Alignment::leading});
				}
			};
		}

		auto body() const
		{
			auto w = app();
			auto m = &w->collection(page);
			auto search = [m, page = page](Size slot)
			{
				auto prompt = page == Page::foundry ? "Search Foundry" :
				              page == Page::relics  ? "Search relics or rewards" :
				                                      "Search items and components";
				return SearchCapsule{.editor = m->searchEditor,
					.query = m->filter.binding<&Filter::search>(),
					.editing = m->editing,
					.prompt = prompt,
					.width = slot.width};
			};
			auto mode = [m](Method method, std::string text, std::string icon_name, double span)
			{
				return Button([m, method] { m->edit([=](Filter& f) { f.method = method; }); })
				{
					HStack({.spacing = 4})
					{
						icon(icon_name, 17);
						label(text);
					}
					.frame({.width = span, .height = 30});
				}
				.buttonStyle(Tint{m->filter->method == method ? accent : tile, 15});
			};
			return VStack({.spacing = 8})
			{
				FittingLayout(AdaptiveRow{.width = width, .minimum = {132, 32}, .spacing = 10, .lineSpacing = 8},
					search, CategoryTabs{.layout = {page}}, tools());
				if (page == Page::foundry)
				{
					if (auto& material = w->navigation->material(); material)
					{
						Button(material->name + "  x", [w] { w->navigate([](Navigation& n) { n.foundry(); }); })
							.buttonStyle(Pill{std::min(330., width), true, 26});
					}
					if (auto& data = m->catalog(); data)
					{
						label(std::to_string(data->rows->size()) + " items", 12, muted)
							.frame({.width = width, .height = 14, .alignment = Alignment::trailing});
					}
				}
				if (page == Page::mastery)
				{
					HStack({.spacing = 6})
					{
						mode(Method::easy, "Easy", "ui/mastery_easy", 79);
						mode(Method::relics, "From relics", "activity/axi", 132);
						mode(Method::platinum, "With platinum", "warframe/platinum", 132);
					};
				}
				if (page == Page::relics)
				{
					relic_options();
				}
			}
			.width(width);
		}
	};
} // namespace retinue::wfgui::views
