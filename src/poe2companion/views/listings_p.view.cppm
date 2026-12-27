module;
#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:listings_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :listing_row_p;
import :exchange_row_p;
import :usage_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct ListingTable
	{
		ListingColumns fields;
		double step{}, demand{};

		static ListingTable current()
		{
			auto& t = windowState().trade_view;
			bool market = !windowState().item();
			auto step = market && t.exchange ? ExchangeRow::height : 32.;
			auto size =
				t.exchange ? (t.book.rows ? t.book.rows->size() : 0) : (t.results ? t.results->listings.size() : 0);
			return {listing_columns(t, market), step, size * step};
		}

		auto header() const
		{
			auto& p = host();
			auto& t = windowState().trade_view;
			auto& d = t.draft;
			bool market = !windowState().item();
			auto amount = t.results ? std::format("{}/{}", t.results->listings.size(), t.results->total) : "";
			auto seconds = p.quota->seconds;
			auto previous = t.results && t.results->stale;
			auto failed = !t.result_error.empty();
			auto status = failed       ? (previous ? "Unable to update results" : "Unable to fetch data") :
			              t.fetching() ? (previous ? "Updating results..." : "Fetching...") :
			              t.busy(Interest::listing_stats) ? "Loading stats..." :
			              previous                        ? "Showing previous results" :
			                                                "Results from pathofexile2.com/trade";
			auto label = failed && seconds ? std::format("{} ({}s)", status, seconds) :
			             seconds           ? std::format("Retry in {}s", seconds) :
			                                 std::string(status);
			return VStack({.spacing = 8})
			{
				HStack()
				{
					caption(amount).width(58);
					Button(perform(&Model::open_results))
					{
						caption(label, failed || seconds || (previous && !t.fetching()) ? warning : pale)
							.width(t.exchange ? (market ? 280. : 316.) : 248.);
					}
					.help(failed ? trade_notice(t.result_error) : "")
						.disabled(failed || previous || seconds || t.fetching() || t.busy(Interest::listing_stats));
					if (!t.exchange)
					{
						Button(perform(&Model::watch_results))
						{
							Text("Live").font({.size = 12, .family = 3}).width(32);
						}
						.buttonStyle(TextAction{}).disabled(previous);
					}
					if (!t.exchange || market)
					{
						Button(perform(&Model::save_search))
						{
							Text("Save").font({.size = 12, .family = 3}).width(36);
						}
						.buttonStyle(TextAction{});
					}
					Button(perform(&Model::refresh))
					{
						sprite("refresh", 12, 12).frame({.width = 26, .height = 20});
					}
					.buttonStyle(RowButton{}).disabled(seconds || t.fetching());
				};
				if (windowState().evaluation() && t.exchange)
				{
					dropdown(option_label(t, Picker::currency), Picker::currency, 400);
				}
				else if (windowState().evaluation())
				{
					HStack({.spacing = 8})
					{
						dropdown(option_label(t, Picker::currency), Picker::currency, 128);
						dropdown(option_label(t, Picker::status), Picker::status, 128);
						dropdown(option_label(t, Picker::indexed), Picker::indexed, 128);
					};
				}
				VStack()
				{
					HStack()
					{
						ForEach(
							*fields, [](Column c) { return unsigned(c.kind); },
							[&](Column c)
							{
								std::string title = c.title;
								if (c.sort && d.sort == c.sort) title = (d.descending ? "\u2193 " : "\u2191 ") + title;
								return Group()
								{
									if (c.sort)
									{
										Button(perform(&Model::sort_by, std::string(c.sort)))
										{
											column(title, c.width, ink, 2);
										}
										.disabled(!t.exchange && seconds);
									}
									else
									{
										column(title, c.width, ink, 2, c.kind == Cell::account);
									}
								};
							});
					}
					.frame({.width = 400, .height = 32, .alignment = Alignment::leading})
						.background({0xff33312b}, {.cornerRadius = 3});
					if (!demand)
					{
						column(t.fetching() ? "Searching..." : "No results", 400);
					}
				}
				.background(stone, {.cornerRadius = 3});
			};
		}
	};

	struct Listings : View
	{
		ListingTable table;
		double height;
		auto body() const
		{
			auto& p = host();
			auto& m = p.model();
			auto& t = windowState().trade_view;
			unsigned count = t.results ? t.results->listings.size() : 0;
			auto position = windowState().results;
			if (m.top() == windowState().panel && count && t.results->next && !t.fetching() && !windowState().detail)
			{
				position = position.onScrollGeometryChange(
					[count](ScrollGeometry const& g)
					{
						return g.content > 0 && Trade::page_due(count, count * g.visibleEnd / g.content, g.offset > 0,
													g.viewport >= g.content);
					},
					[&p, count, batch = t.publication, stamp = m.generation, pane = m.foreground](bool due)
					{
						if (!due) return;
						p.model.update(
							[&](Model& state)
							{
								auto& trade = state.front().trade_view;
								if (!state.trade_active() || pane != state.foreground || stamp != state.generation ||
									batch != trade.publication || state.front().detail || !trade.results ||
									count != trade.results->listings.size())
									return false;
								return trade.request_page();
							});
					});
			}
			auto market = !windowState().item();
			auto fields = table.fields;
			auto rows = t.book.rows;
			auto grid = GridLayout{.viewport = {400, std::min(table.demand, height)},
				.minimum_cell = {listing_width, table.step},
				.gap = {},
				.inset = {},
				.track = 6,
				.thumb = dim,
				.indicator = {.background = edge, .minimumLength = 12, .rounded = false, .jumpToClick = true}};
			return VStack()
			{
				if (t.exchange && rows && !rows->empty())
				{
					LazyVGrid(
						grid, position, rows, [batch = t.publication](ExchangeLine line)
						{ return (batch << 32) | (line.seller << 16) | (line.heading ? 0 : line.offer + 1); },
						[market, fields](ExchangeLine line)
						{
							return Group()
							{
								if (market)
								{
									ExchangeRow{.line = line};
								}
								else
								{
									ListingRow{.index = line.seller, .fields = fields, .offer = line.offer};
								}
							};
						});
				}
				else if (!t.exchange && count > 0)
				{
					LazyVGrid(
						grid, position, t.listing_order(),
						[batch = t.publication](unsigned i) { return (batch << 32) | i; },
						[fields](unsigned i) { return ListingRow{.index = i, .fields = fields}; });
				}
			}
			.background(stone, {.cornerRadius = 3});
		}
	};
} // namespace retinue::poe2::companion::views
