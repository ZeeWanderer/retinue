module;
#include <algorithm>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:estimate_factors_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :skeleton_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct EstimateFactors : View
	{
		static double height(Trade const& t)
		{
			auto& price = t.estimates.front();
			if (t.busy(Interest::factors)) return 32;
			return 16 * std::max<std::size_t>(1, price.suggested.size() + price.lowering.size()) +
			       (price.suggested.empty() ? 0 : 26);
		}

		auto body() const
		{
			auto& t = windowState().trade_view;
			auto& price = t.estimates.front();
			auto group = [&](auto& ids, bool positive)
			{
				return rows(ids,
					[&](auto& id, unsigned)
					{
						auto& mods = t.item->modifiers;
						auto it = std::ranges::find(mods, id, &trade::Modifier::id);
						return Group()
						{
							if (it != mods.end())
							{
								caption((positive ? "+  " : "-  ") + it->text,
									positive ? Color{0xff79c174} : Color{0xffe3836d}, 11)
									.minimumScaleFactor(.8)
									.frame({.width = 384, .height = 16})
									.clipped();
							}
						};
					});
			};
			return VStack()
			{
				if (t.busy(Interest::factors))
				{
					pending_lines(
						[](Skeleton bars)
						{
							auto factor = [&](double fraction)
							{
								return HStack()
								{
									bars.line(384 * fraction, 16)
										.frame({.width = 352, .alignment = Alignment::leading});
									bars.line(32, 16);
								};
							};
							return VStack()
							{
								factor(.46);
								factor(.34);
							};
						});
				}
				else
				{
					group(price.suggested, true);
					group(price.lowering, false);
					if (price.suggested.empty() && price.lowering.empty())
					{
						caption("Estimate details unavailable", dim, 11).height(16);
					}
					if (!price.suggested.empty())
					{
						Button(perform(&Model::apply_suggestions))
						{
							Text("Apply suggested filters")
								.font({.size = 12, .family = 3})
								.frame({.width = 384, .height = 26});
						}
						.buttonStyle(TextAction{ink});
					}
				}
			}
			.height(height(t));
		}
	};
} // namespace retinue::poe2::companion::views
