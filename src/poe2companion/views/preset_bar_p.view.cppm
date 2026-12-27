module;
#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <utility>

module retinue.poe2.companion.overlay:preset_bar_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :item_style_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct PresetBar : View
	{
		std::vector<unsigned> choices;
		unsigned columns{2};
		static PresetBar for_item(Trade const& t)
		{
			PresetBar bar;
			auto& rules = t.profiles().rules;
			for (unsigned i = 0; i < rules.size(); ++i)
				if (t.available(rules[i])) bar.choices.push_back(i);
			if (bar.choices.size() < 2) bar.choices.clear();
			if (bar.choices.size() == 3 && !rules[bar.choices[0]].custom() && !rules[bar.choices[1]].custom() &&
				!rules[bar.choices[2]].custom())
				bar.columns = 3;
			return bar;
		}
		unsigned rows() const
		{
			return (choices.size() + columns - 1) / columns;
		}
		double height() const
		{
			return choices.empty() ? 0. : 10. + 31 * rows();
		}

		static std::string hint(Rule const& rule, trade::Item const& item)
		{
			switch (rule.key.kind)
			{
			case Profile::base: return "Match base, item level and fixed modifiers";
			case Profile::quick:
				if (item.ranking == "unavailable") return "Ranking unavailable; select modifiers manually";
				return "Include the highest-ranked filters";
			case Profile::exact: return "Include all supported modifiers";
			case Profile::broad:
				return item.offer_exact ?
				           "Widen ranges by 10% and drop the lowest-ranked filter when several are selected" :
				           "Widen selected ranges by 10%";
			case Profile::custom: return rule.name;
			}
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			auto radio = [&](unsigned index)
			{
				auto& rule = t.profiles().rules[choices[index]];
				bool current = t.profile == rule.key;
				return Button(perform(&Model::use_profile, rule.key))
				{
					HStack({.spacing = 4})
					{
						sprite(current ? "profile-radio-selected" : "profile-radio", 16, 16);
						if (rule.custom())
						{
							caption(rule.name, current ? pale : dim, 14).minimumScaleFactor(.85).width(164).clipped();
						}
						else
						{
							caption(rule.name, dim, 14);
						}
					};
				}
				.help(hint(rule, *t.item));
			};
			return VStack()
			{
				sprite(style(t.item->rarity).name + "-divider", 177, 6).height(10);
				ForEach(indices(rows()), std::identity{},
					[&](unsigned i)
					{
						return HStack({.spacing = 12})
						{
							ForEach(indices(std::min<unsigned>(columns, choices.size() - i * columns)), std::identity{},
								[&](unsigned j) { return radio(i * columns + j); });
						}
						.height(31);
					});
			}
			.frame({.width = 400, .height = height()}).background(stone, {.cornerRadius = 3});
		}
	};
} // namespace retinue::poe2::companion::views
