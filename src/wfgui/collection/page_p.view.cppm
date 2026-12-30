module;
#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <cmath>
#include <span>
#include <vector>

module retinue.wfgui.app:page_p;
import :model;
import :style_p;
import :equipment_p;
import :mastery_p;
import :stock_p;
import :relic_p;
import :toolbar_p;
import :progress_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline Scroll collection_scroll(Workbench* w, Page page, std::shared_ptr<Catalog const> data)
	{
		auto& model = w->collection(page);
		auto position = model.offset.onScrollGeometryChange(
			[w, page, data](ScrollGeometry const& frame)
			{
				auto& current = w->collection(page);
				if (current.catalog() == data) current.accepted = frame;
			});
		if (page == Page::foundry) return position;
		return position.onScrollGeometryChange(&ScrollGeometry::visibleItems,
			[w, page, data](std::optional<GridRange> range)
			{
				if (!range || w->collection(page).catalog() != data) return;
				std::vector<std::string> paths;
				paths.reserve(range->end - range->first);
				for (auto i = range->first; i < range->end; ++i) paths.push_back((*data->rows)[i].id());
				w->desktop.visible_values(std::move(paths));
			});
	}

	struct CollectionPage : View
	{
		Page page;
		Size size;
		struct EmptyState
		{
			std::string message;
			bool failed;
		};

		EmptyState emptyState() const
		{
			auto w = app();
			auto& m = w->collection(page);
			bool relics = page == Page::relics;
			bool stacks = page == Page::inventory;
			bool mastery = page == Page::mastery;
			auto& inventory = w->arsenal();
			auto issue = relics ? w->relics->error : inventory.error;
			auto pending = relics ? !w->relics->value : !inventory.value;
			bool unknown = !pending && inventory.value &&
			               ((page == Page::inventory && !inventory.value->observed) ||
							   (mastery && !inventory.value->equipment_observed));
			if (stacks && ranked_tab(m.filter->category) && inventory.value && !unknown)
			{
				unknown = !inventory.value->upgrades.revision;
				if (!unknown)
				{
					auto& selected = w->upgrades();
					if (issue.empty()) issue = selected.error;
					pending = !selected.value || selected.value->arcanes != (m.filter->category == 3);
				}
			}
			if (stacks && m.filter->category == 5 && inventory.value && !unknown)
			{
				auto& sets = w->appraisals();
				if (issue.empty()) issue = sets.error;
				pending = !sets.value || sets.value->scope != service::AppraisalScope::sets ||
				          sets.value->arsenal != inventory.value->cursor;
			}
			auto empty = !issue.empty() ? std::string(issue) :
			             pending        ? "Loading..." :
			             unknown        ? "Waiting for Warframe inventory" :
			                              "No matching items";
			return {std::move(empty), !issue.empty()};
		}

		auto body() const
		{
			auto w = app();
			auto data = w->collection(page).catalog();
			bool relics = page == Page::relics;
			bool stacks = page == Page::inventory;
			bool mastery = page == Page::mastery;
			double width = size.width - 24;
			auto [empty, failed] = emptyState();
			FittingLayout(RemainingColumn{.size = {size.width - 8, std::max(0., size.height - 14)}, .spacing = 10})
			{
				VStack({.spacing = 8})
				{
					if (mastery)
					{
						MasteryProgress{.width = width};
					}
					Toolbar{.page = page, .width = width};
				}
				.width(width).inspectionID<"page.toolbar">();
			}
			.content()
			{
				[ w, page = page, mastery, stacks, relics, data, width, empty, failed ](Size slot) in
				auto& m = w->collection(page);
				auto grid = GridLayout{.viewport = slot,
					.minimum_cell = {relics  ? 365. :
									 stacks  ? 360. :
									 mastery ? 370. :
											   256.,
						relics  ? 104. :
						stacks  ? 130. :
						mastery ? 88. :
								  142.},
					.gap = {8, 8},
					.inset = {.trailing = 6, .bottom = 14, .leading = 8},
					.track = 5,
					.thumb = {0x70ffffff}};
				ZStack()
				{
					if (relics && data)
					{
						auto owned = m.filter->options[unsigned(Facet::owned)] == true;
						auto sort = m.filter->sort;
						LazyVGrid(grid, collection_scroll(w, page, data), data->rows, \.key)
						{
							[ w, owned, sort ] item, cell in
							Relic{.card = item,
								.picture = w->image(item.image()),
								.size = cell,
								.owned_only = owned,
								.sort = sort};
						};
					}
					else if (data)
					{
						if (mastery)
						{
							LazyVGrid(grid, collection_scroll(w, page, data), data->rows, \.key)
							{
								[w] item, cell in
								Mastery{.card = item, .picture = w->image(item.image()), .size = cell};
							};
						}
						else if (stacks)
						{
							auto ratio = m.filter->ordering(page).sort == Sort::ratio;
							LazyVGrid(grid, collection_scroll(w, page, data), data->rows, \.key)
							{
								[ w, ratio ] item, cell in
								Stock{.card = item, .picture = w->image(item.image()), .size = cell, .ratio = ratio};
							};
						}
						else
						{
							LazyVGrid(grid, collection_scroll(w, page, data), data->rows, \.key)
							{
								[w] item in
								Equipment{.card = item, .picture = w->image(item.image())};
							};
						}
					}
					if (!data || data->rows->empty())
					{
						label(empty, 16, failed ? red : muted).width(width);
					}
				}
				.frame({.width = grid.viewport.width, .height = grid.viewport.height}).inspectionID<"page.grid">();
			}
			.padding({.top = 14})
				.frame({.width = size.width, .height = size.height, .alignment = Alignment::top})
				.clipped();
		}
	};
} // namespace retinue::wfgui::views
