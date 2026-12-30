module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:filters_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :choices_p;
import :stat_group_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Filters : View
	{
		static std::string currencies(Trade const& t, Picker side)
		{
			auto& ids = t.side(side);
			if (ids.empty()) return "Select currency";
			std::string label;
			for (auto& id : ids)
			{
				if (!label.empty()) label += ", ";
				auto i = std::ranges::find(t.options, id, &trade::Choice::id);
				label += i != t.options.end() && !i->label.empty() ? i->label :
				         id == "exalted"                           ? "Exalted Orb" :
				         id == "divine"                            ? "Divine Orb" :
				                                                     windowCurrencies().label(id);
			}
			return ids.size() == 1 ? label : "(" + std::to_string(ids.size()) + ") " + label;
		}
		[[retinue::ViewBuilder]]
		static auto groupBySeller(bool ungrouped)
		{
			Button(perform(&Model::group_by_seller))
			{
				HStack({.spacing = 5})
				{
					RoundedRectangle{.cornerRadius = 2}
						.fill(ungrouped ? stone : pale)
						.frame({.width = 12, .height = 12})
						.border(edge, {.cornerRadius = 2});
					caption("Group by seller", ink);
				};
			};
		}

		auto body() const
		{
			auto& m = windowState();
			auto& t = m.trade_view;
			auto& d = t.draft;
			VStack({.spacing = 8})
			{
				if (t.exchange)
				{
					VStack({.spacing = 8})
					{
						HStack()
						{
							VStack({.spacing = 6})
							{
								HStack()
								{
									section("Have", 56, pale);
									market_control(
										dropdown(currencies(t, Picker::have), Picker::have, 252), have_button);
								};
								HStack()
								{
									section("Want", 56, pale);
									market_control(
										dropdown(currencies(t, Picker::want), Picker::want, 252), want_button);
								};
							};
							Spacer();
							Button("Swap", perform(&Model::swap_currencies)).buttonStyle(PanelButton{80});
						}
						.width(400);
						HStack({.spacing = 8})
						{
							dropdown(option_label(t, Picker::status), Picker::status, 196);
							groupBySeller(d.ungrouped).width(196);
						};
						HStack({.spacing = 8})
						{
							section("Stock count", 144, pale);
							input(price_min, 120, amount(d.stock.min), "Min");
							input(price_max, 120, amount(d.stock.max), "Max");
						};
					};
				}
				else
				{
					bool selected = t.picker != Picker::base && !d.base.empty();
					bool unique = !d.name.empty() && d.name != d.base;
					auto name = t.picker == Picker::base ? t.needle : unique ? d.name : d.base;
					VStack({.spacing = 8})
					{
						VStack()
						{
							HStack()
							{
								section(!selected ? "Item name or base" :
										unique    ? d.base :
													"Item base",
									selected ? 210 : 400, pale);
								if (selected)
								{
									groupBySeller(d.ungrouped).width(190);
								}
							};
							finder_input(400, name, "Search items").scrollTarget(query);
							if (t.picker == Picker::base)
							{
								ScrollView({{400, 28. * Panels::finder_rows}, 6, brass}, m.menu)
								{
									Choices{};
								};
							}
						};
						HStack({.spacing = 8})
						{
							section("Price", 52, pale);
							limits(price_min, d.price);
							dropdown(option_label(t, Picker::currency), Picker::currency, 212);
						};
						HStack({.spacing = 8})
						{
							dropdown(option_label(t, Picker::status), Picker::status, 196);
							dropdown(option_label(t, Picker::indexed), Picker::indexed, 196);
						};
						if (selected)
						{
							VStack({.spacing = 8})
							{
								HStack({.spacing = 8})
								{
									if (unique)
									{
										section("Unique", 196, pale);
									}
									else
									{
										dropdown(d.rarity.empty()   ? "Rarity" :
												 d.rarity == "rare" ? "Rare" :
																	  d.rarity,
											Picker::rarity, 196);
									}
									section("Item level", 68, pale);
									limits(level_min, d.level);
								};
								StatGroup{};
							};
						}
					};
				}
			};
		}
	};
} // namespace retinue::poe2::companion::views
