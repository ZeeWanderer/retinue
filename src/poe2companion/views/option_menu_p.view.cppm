module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:option_menu_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct OptionMenu : View
	{
		static unsigned count(Model const& m)
		{
			auto& catalog = m.front().trade_view.catalog;
			return catalog ? catalog->choices.size() + catalog->next.has_value() : 0;
		}
		static Size preferred(Model const& m)
		{
			return {std::clamp(m.front().anchor.width, 184., 360.), std::clamp(double(count(m)), 1., 10.) * 30 + 8};
		}
		auto body() const
		{
			auto& m = host().model();
			auto& t = m.front().trade_view;
			auto n = count(m);
			auto& frame = currentWindow().available;
			auto w = frame.width;
			auto row = [&](std::string title)
			{
				return caption(std::move(title), ink)
				    .minimumScaleFactor(.82)
				    .frame({.width = w - 26, .height = 30, .alignment = Alignment::leading})
				    .clipped()
				    .padding(Edge::horizontal, 6);
			};
			auto current = [&]() -> std::string
			{
				auto& d = t.draft;
				switch (t.picker)
				{
				case Picker::league: return d.league;
				case Picker::rarity:
					if (!t.item) return d.rarity;
					if (d.rarity == "any") return {};
					if (!d.rarity.empty()) return d.rarity;
					return t.item->rarity == "Rare" ? "rare" : t.item->rarity == "Magic" ? "magic" : "normal";
				case Picker::indexed: return d.indexed;
				case Picker::status: return d.status;
				case Picker::currency: return d.currency;
				default: return d.name;
				}
			}();
			return ScrollView({{w - 8, frame.height - 8}, 6, brass}, m.front().menu)
			{
				VStack()
				{
					if (!n)
					{
						row(t.busy(Interest::catalog) ? "Loading..." : "No matches");
					}
					if (t.catalog)
					{
						auto const& list = *t.catalog;
						VStack()
						{
							rows(list.choices,
								[&](auto& entry, unsigned i)
								{
									bool chosen = t.picker == Picker::condition ?
									                  std::ranges::contains(t.draft.conditions, entry.id) :
									                  entry.id == current;
									return Button(perform(&Model::choose, i))
									{
										row(entry.label.empty() ? entry.id : entry.label);
									}
									.buttonStyle(RowButton{chosen ? Color{0xff393731} : Color{}});
								});
							if (bool(list.next))
							{
								Button(perform(&Model::next_choices))
								{
									row("More");
								}
								.buttonStyle(RowButton{});
							}
						};
					}
				};
			}
			.padding(4)
				.background({0xff171512}, {.cornerRadius = 3})
				.border(edge, {.cornerRadius = 3})
				.blocksPointerEvents();
		}
	};
} // namespace retinue::poe2::companion::views
