module;
#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:market_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :usage_p;
import :listings_p;
import :window_title_p;
import :item_title_p;
import :item_body_p;
import :choices_p;
import :filters_p;
import :search_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Market : View
	{
		double available;
		auto body() const
		{
			auto& m = host().model();
			auto& t = windowState().trade_view;
			bool picker = t.picker != Picker::none && t.picker != Picker::base;
			auto index = windowState().detail;
			bool detail = index && t.results && *index < t.results->listings.size();
			bool search = !picker && !detail;
			bool expanded = search && t.picker == Picker::none && t.expanded && t.results;
			auto message = windowState().invalid                        ? "Invalid range" :
			               m.top() != Panel::market || m.status.empty() ? trade_notice(t.message) :
			                                                              m.status;
			return ScrollView({{424, available}, 6, brass}, windowState().rows)
			{
				VStack()
				{
					WindowTitle{};
					if (picker)
					{
						HStack({.spacing = 8})
						{
							Button(t.currency_side() ? "Done" : "Back", perform(&Model::back))
								.buttonStyle(PanelButton{72});
							if (t.currency_side())
							{
								finder_input(232, t.needle, t.picker == Picker::have ? "Have" : "Want");
								Button("Clear", perform(&Model::clear_side)).buttonStyle(PanelButton{80});
							}
							else if (t.picker == Picker::stat)
							{
								finder_input(320, t.needle);
							}
							else if (t.picker != Picker::group_mode && t.picker != Picker::stat_option)
							{
								input(query, 320, t.needle);
							}
							else
							{
								section(t.picker == Picker::group_mode ? "Group mode" : "Stat value", 320, pale);
							}
						}
						.padding(Edge::top, 8);
					}
				};
				VStack()
				{
					if (picker)
					{
						Choices{};
					}
					if (detail)
					{
						ItemTitle{.listing = index};
						ItemBody{.rail = false, .listing = index};
					}
					if (search)
					{
						Filters{};
					}
				}
				.padding({.top = 8, .bottom = 8, .leading = 12});
				VStack({.spacing = 8})
				{
					if (!message.empty())
					{
						section(message, 396, warning);
					}
					if (search)
					{
						if (expanded)
						{
							auto table = ListingTable::current();
							VStack()
							{
								table.header();
								if (table.demand)
								{
									Listings{.table = table, .height = std::min(256., available * .37)};
								}
							};
						}
						else
						{
							Search{};
						}
					}
					if (detail)
					{
						bool whisper = !t.results->listings[*index].whisper.empty();
						HStack({.spacing = 8})
						{
							Button("Back", perform(&Model::back)).buttonStyle(PanelButton{whisper ? 196 : 400});
							if (whisper)
							{
								Button("Copy whisper", perform(&Model::copy_whisper, *index))
									.buttonStyle(PanelButton{196});
							}
						};
					}
					Usage{};
				}
				.padding(Edge::bottom, 12);
			}
			.background(m.primary.item() ? Color{0xff030302} : Color{0xdc030302}, {.cornerRadius = 3})
				.blocksPointerEvents()
				.animation(Animation::spring(std::chrono::milliseconds(550)), expanded);
		}
	};
} // namespace retinue::poe2::companion::views
