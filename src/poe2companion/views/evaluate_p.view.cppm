module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <string>
#include <tuple>
#include <utility>

module retinue.poe2.companion.overlay:evaluate_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :usage_p;
import :listings_p;
import :window_title_p;
import :item_title_p;
import :item_body_p;
import :variant_choices_p;
import :preset_bar_p;
import :estimate_p;
import :exchange_quote_p;
import :range_input_p;
import :search_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct EvaluateLayout
	{
		double available, demand;
		enum Slot : std::size_t
		{
			title,
			item,
			details,
			actions,
			usage,
			count
		};
		using Sizes = std::array<Size, count>;
		static constexpr std::array measurementOrder{title, actions, usage, details, item};
		static constexpr std::size_t contentIndex = usage;
		static constexpr double inset = 12;

		static double section(Size size)
		{
			return size.height > 0 ? 8 + size.height : 0;
		}
		double budget(Sizes const& s) const
		{
			return std::max(0., available - s[title].height - section(s[actions]) - section(s[usage]) - inset);
		}
		Proposal proposal(std::size_t slot, Sizes const& s) const
		{
			if (slot == details)
			{
				// Very tall presets and factors must not push either scroller offscreen.
				return {400, std::max(0., budget(s) - 60 - std::min(demand, 32.))};
			}
			if (slot == item)
			{
				auto space = std::max(0., budget(s) - s[details].height);
				auto reserve = std::min({demand, std::max(32., space * .43), std::max(0., space - 60)});
				return {400, space - reserve};
			}
			return {slot == title ? 424. : 400., {}};
		}
		Allocation<count> place(Sizes const& s) const
		{
			auto height = std::min(demand, std::max(0., budget(s) - s[details].height - s[item].height));
			auto top = s[title].height;
			auto middle = top + s[item].height;
			auto controls = middle + s[details].height;
			auto grid = controls + section(s[actions]);
			auto bottom = grid + height + section(s[usage]);
			return {{424, bottom + inset},
				{Point{}, Point{inset, top}, Point{inset, middle}, Point{inset, grid - s[actions].height},
					Point{inset, bottom - s[usage].height}},
				{inset, grid, 400, height}};
		}
	};

	struct Evaluate : View
	{
		// Sample the disclosure before allocating either viewport. Interpolating
		// only the final grid box can expose rows that were never mounted.
		struct PriceSection : View
		{
			bool quote, estimate;
			double extent;
			auto animatableData()
			{
				return std::tie(extent);
			}
			auto body() const
			{
				return ZStack()
				{
					if (quote)
					{
						ExchangeQuote{};
					}
					else if (estimate)
					{
						Estimate{};
					}
				}
				.padding(Edge::top, 8).frame({.width = 400, .height = extent, .alignment = Alignment::top}).clipped();
			}
		};

		double available;
		auto body() const
		{
			auto& m = host().model();
			auto& t = windowState().trade_view;
			bool inspect = windowState().panel == Panel::inspect;
			bool ready = t.item.has_value();
			bool reading = !ready && ((m.copying && &windowState() == &m.primary) || t.busy(Interest::item));
			bool selecting = !inspect && t.choosing_variant();
			bool warnings = inspect && ready && waystone(*t.item);
			bool rail = !inspect && !selecting && (!ready || t.item->unavailable.empty());
			auto profiles = rail && ready && !t.exchange ? PresetBar::for_item(t) : PresetBar{};
			bool quote =
				rail && t.exchange && (t.busy(Interest::prices) || (!t.prices.empty() && t.prices.front().value > 0));
			bool estimate = rail && !t.exchange && (t.busy(Interest::estimate) || !t.estimates.empty());
			double priceHeight = quote ? ExchangeQuote::height + 8 : estimate ? Estimate::height(t) + 8 : 0;
			double stock = 1;
			if (ready && t.exchange)
				for (auto& row : t.item->modifiers)
					if (row.id == "property.stock") stock = row.value.value_or(1);
			bool expanded = t.expanded && !inspect && t.results;
			auto status = windowState().invalid                               ? "Invalid range" :
			              m.top() == windowState().panel && !m.status.empty() ? m.status :
			                                                                    trade_notice(t.message);
			auto unlisted = ready && !t.item->unavailable.empty() && status.empty();
			auto table = expanded && ready && rail ? ListingTable::current() : ListingTable{};
			auto title = VStack({.spacing = 12})
			{
				WindowTitle{};
				if (selecting)
				{
					caption("Select Item", ink, 16, 1).padding(Edge::bottom, 8);
				}
				else
				{
					ItemTitle{}.id(ready);
				}
			};
			auto item = ZStack(Alignment::topLeading)
			{
				if (selecting)
				{
					VariantChoices{.available = available};
				}
				else if (ready)
				{
					ScrollView(
						{.limit = {(rail ? 546. : 402.), available},
							.track = 2,
							.thumb = dim,
							.indicator = {.background = edge, .trailingInset = rail ? 147. : 3., .rounded = false},
							.fit = ScrollFit::proposal},
						windowState().rows)
					{
						if (rail && t.exchange)
						{
							HStack({.spacing = 12})
							{
								HStack()
								{
									caption("Stock: ", itemLabel, 14.4, 1);
									caption(amount(stock), {0xffffffff}, 14.4, 1);
								}
								.background(highlight).width(400);
								range(price_min, t.draft.stock, true).width(132);
							}
							.height(33);
						}
						else
						{
							ItemBody{.rail = rail};
						}
					}
					.background(stone, {.inset = {.trailing = (rail ? 146. : 2.)}})
						.background(rail ? stone : Color{0}, {.inset = {.trailing = 2, .leading = 412}})
						.frame({.width = 400, .alignment = Alignment::leading});
				}
				else
				{
					Rectangle{}.fill(stone).frame({.width = 400, .height = 32});
				}
			};
			auto position = ui::state<"evaluate-details">([] { return Scroll{}; })();
			auto details =
				ScrollView({.limit = {404, available}, .track = 4, .thumb = dim, .fit = ScrollFit::overflow}, position)
			{
				VStack()
				{
					if (!profiles.choices.empty())
					{
						std::move(profiles);
					}
					PriceSection{.quote = quote, .estimate = estimate, .extent = priceHeight}
						.animation({std::chrono::milliseconds(180), Curve::ease_out}, priceHeight)
						.id(ready && !selecting);
					if (unlisted)
					{
						caption(trade_notice(t.item->unavailable), dim, 12)
							.minimumScaleFactor(.85)
							.frame({.width = 400, .height = 18})
							.padding(Edge::top, 8);
					}
					else if (!status.empty())
					{
						HStack({.spacing = 8})
						{
							sprite("search-error", 16, 16);
							caption(status, warning)
								.frame({.width = 355, .height = 28, .alignment = Alignment::leading})
								.clipped();
						}
						.width(400).background(stone, {.cornerRadius = 3}).padding(Edge::top, 8);
					}
				}
				.width(400);
			};
			auto actions = VStack({.spacing = 8})
			{
				if (reading)
				{
					Button("Reading item...", perform(&Model::search))
						.buttonStyle(PrimaryButton{.search = !inspect, .waiting = true})
						.allowsHitTesting(false);
				}
				else if (ready && rail)
				{
					Group()
					{
						if (expanded)
						{
							table.header();
						}
						else
						{
							Search{};
						}
					}
					.transition({});
				}
				if (ready && inspect)
				{
					if (warnings)
					{
						auto summary = summarize(*t.item, m.files.settings);
						caption(summary.message,
							summary.matches ? warning :
							summary.partial ? dim :
											  selected,
							13)
							.multiline()
							.width(400)
							.padding(Edge::vertical, 3);
					}
					Button("Wiki", perform(&Model::open_wiki))
						.buttonStyle(PrimaryButton{})
						.help("Open item on the wiki");
				}
			};
			auto usage = ZStack()
			{
				if (!inspect && !selecting)
				{
					Usage{};
				}
			};
			auto results = [table](Size slot)
			{
				return VStack()
				{
					Group()
					{
						if (table.demand)
						{
							Listings{.table = table, .height = slot.height};
						}
					}
					.transition({});
				};
			};
			return FittingLayout(EvaluateLayout{available, std::min(256., table.demand)}, results, std::move(title),
				std::move(item), std::move(details), std::move(actions), std::move(usage))
			    .clipped(Edge::vertical)
			    .background(
					m.market.panel == Panel::market ? Color{0xff030302} : Color{0xdc030302}, {.cornerRadius = 3})
			    .blocksPointerEvents()
			    .animation(Animation::spring(std::chrono::milliseconds(550)), expanded)
			    .animation({std::chrono::milliseconds(180), Curve::ease_out}, ready)
			    .animation({std::chrono::milliseconds(180), Curve::ease_out}, selecting);
		}
	};
} // namespace retinue::poe2::companion::views
