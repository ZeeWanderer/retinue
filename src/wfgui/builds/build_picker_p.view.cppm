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

module retinue.wfgui.app:build_picker_p;
import :model;
import :style_p;
import :build_item_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct BuildPicker : View
	{
		PlannerTab tab;
		Size size;

		static auto choices(service::Arsenal const* catalog, PlannerBrowse const& browse)
		{
			auto items = std::make_shared<std::vector<unsigned>>();
			std::vector<std::string> categories{""};
			auto fold = [](unsigned char a, unsigned char b)
			{
				return std::tolower(a) == std::tolower(b);
			};
			if (catalog)
				for (unsigned i = 0; i < catalog->items.size(); ++i)
				{
					auto& row = catalog->items[i];
					if (row.category.empty()) continue;
					if (std::ranges::find(categories, row.category) == categories.end())
						categories.push_back(row.category);
					if (!browse.category().empty() && row.category != browse.category()) continue;
					if (!browse.filter().empty() && std::ranges::search(row.name, browse.filter(), fold).empty())
						continue;
					items->push_back(i);
				}
			std::ranges::sort(categories);
			std::ranges::sort(*items, {}, [&](unsigned i) -> auto const& { return catalog->items[i].name; });
			return std::pair{std::move(items), std::move(categories)};
		}

		auto body() const
		{
			auto w = app();
			auto m = &w->planner;
			auto b = tab == PlannerTab::equipment ? &m->equipment : &m->discover;
			auto catalog = w->arsenal->value;
			auto [items, categories] = choices(catalog.get(), *b);
			double width = size.width - 32;
			auto columns = std::max(1u, unsigned((width + 5) / 110));
			auto rows = (categories.size() + (tab == PlannerTab::discover) + columns - 1) / columns;
			auto cell = (width - 5 * (columns - 1)) / columns;
			double header = 30 + 8 + 31 * rows - 5;
			auto grid = GridLayout{.viewport = {size.width - 8, std::max(1., size.height - header - 20)},
				.minimum_cell = {198, 68},
				.gap = {8, 8},
				.inset = {.trailing = 6, .bottom = 14, .leading = 10},
				.track = 5,
				.thumb = {0x70ffffff}};
			VStack({.spacing = 10})
			{
				VStack({.spacing = 8})
				{
					HStack({.spacing = 8})
					{
						label(tab == PlannerTab::equipment ? "Equipment" : "Find builds for", 15).width(108);
						field(b->filter.binding().onChange([b](auto const&) { b->list.set(0); }), width - 192);
						label(std::to_string(items->size()) + " items", 13, muted).width(68);
					};
					HFlow({.spacing = 5, .lineSpacing = 5})
					{
						if (tab == PlannerTab::discover)
						{
							Button("Account builds", [m] { m->browse_account(); })
								.buttonStyle(Pill{cell, false, 26})
								.inspectionID<"build.account">();
						}
						ForEach(categories, \.self)
						{
							key in
							Button(key.empty() ? "All" : key,
								[b, key]
								{
									b->category.set(key);
									b->list.set(0);
								})
								.buttonStyle(Pill{cell, b->category() == key, 26});
						};
					}
					.width(width);
				}
				.frame({.width = width, .height = header, .alignment = Alignment::top});
				ZStack()
				{
					if (!catalog)
					{
						label(w->arsenal->error.empty() ? "Loading equipment..." : std::string(w->arsenal->error), 14,
							muted);
					}
					else if (items->empty())
					{
						label("No matching equipment", 15, muted);
					}
					else
					{
						LazyVGrid(grid, b->list, Collection<unsigned>(items),
							[catalog](unsigned i) { return std::hash<std::string>{}(catalog->items[i].id); })
						{
							[ w, tab = tab, catalog ] i, proposal in
							auto& row = catalog->items[i];
							BuildItemCard{.tab = tab,
								.item = {row.id, row.name, row.category, row.owned},
								.picture = w->image(row.image),
								.width = proposal.width};
						};
					}
				}
				.frame({.width = grid.viewport.width, .height = grid.viewport.height});
			}
			.padding({.top = 10})
				.frame({.width = size.width, .height = size.height, .alignment = Alignment::top})
				.clipped();
		}
	};
} // namespace retinue::wfgui::views
