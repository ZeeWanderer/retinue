module;
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:market_search_p;
import :model;
import :style_p;
import :search_p;
import :book_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct MarketSearch : View
	{
		Size size;

		static auto suggestions(Workbench* w, double width)
		{
			auto const& feed = w->lookup.matches();
			auto active = w->lookup.selected();
			auto count = feed.value ? unsigned(feed.value->size()) : 0u;
			auto rows = std::views::iota(0u, count);
			return VStack({.spacing = 2})
			{
				if (!feed.error.empty())
				{
					label(std::string(feed.error), 14, red).height(30);
				}
				else if (!count)
				{
					label(feed.loading ? "Searching..." : "No matches", 14, muted).height(30);
				}
				ForEach(
					rows, [&feed](unsigned i) { return std::hash<std::string>{}((*feed.value)[i].slug); },
					[w, width, active, &feed](unsigned i)
					{
						auto& item = (*feed.value)[i];
						return Button([w, item] { w->prices({{}, item.name, item.slug}); })
						{
							label(item.name)
								.frame({.width = width - 32, .height = 30, .alignment = Alignment::leading})
								.padding(Edge::horizontal, 12);
						}
						.buttonStyle(Tint{active == i ? accent : tile, 4}).help(item.name);
					});
			}
			.width(width - 8)
				.padding(4)
				.background(canvas, {.cornerRadius = 7})
				.border(hover, {.cornerRadius = 7})
				.blocksPointerEvents();
		}

		auto body() const
		{
			auto w = app();
			auto& search = w->lookup;
			auto& feed = search.matches();
			bool open = !search.term().empty() && (feed.value || feed.loading || !feed.error.empty());
			bool failed = !w->account->error.empty();
			auto notice = w->post.issue();
			if (failed && notice.empty()) notice = "Could not refresh Market account";
			auto bookSize = Size{size.width, size.height - 40 - (notice.empty() ? 0 : 64)};
			auto item = w->book_item();
			auto picture = item ? w->image(item->image) : ui::ImageResource{};
			return VStack({.spacing = 8})
			{
				SearchCapsule{.editor = search.editor,
					.query = search.binding(),
					.editing = search.editing,
					.prompt = "Search Warframe.market",
					.width = size.width,
					.fill = true}
					.onSubmit([w] { w->submit_lookup(); });
				if (!notice.empty())
				{
					HStack({.spacing = 6})
					{
						label(notice, 14, red).multiline().width(size.width - (failed ? 80 : 0)).help(notice);
						if (failed)
						{
							Button("Retry", [w] { w->desktop.refresh_account(); })
								.buttonStyle(Pill{74})
								.allowsHitTesting(!w->account->loading);
						}
					}
					.height(56).clipped().inspectionID<"market.post.issue">();
				}
				ZStack(Alignment::top)
				{
					if (w->navigation->listing())
					{
						OrderBook{.size = bookSize, .picture = picture};
					}
					else
					{
						VStack({.spacing = 14})
						{
							label("Search an item to view current listings", 14, muted);
							Button("My orders", [w] { w->select(Page::market); }).buttonStyle(Pill{144});
						}
						.padding({.top = 20});
					}
				}
				.frame({.width = bookSize.width, .height = bookSize.height, .alignment = Alignment::top})
					.covered(open, [w] { w->lookup.dismiss(); })
					.overlay(Alignment::top)
				{
					if (open)
					{
						suggestions(w, size.width);
					}
				};
			};
		}
	};
} // namespace retinue::wfgui::views
