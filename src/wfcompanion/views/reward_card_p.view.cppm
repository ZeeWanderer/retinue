module;
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

module retinue.wf.overlay:reward_card_p;
import :model;
import :style_p;
import :part_slot_p;

namespace retinue::wf::views
{
	using namespace ui;

	inline std::string number(std::optional<unsigned> amount)
	{
		return amount ? std::to_string(*amount) : "--";
	}

	struct RewardCard : View
	{
		Reward reward;
		double width;
		bool operator==(RewardCard const&) const = default;

		auto parts() const
		{
			auto count = reward.parts.size();
			auto fit = std::min(1., (width - 16) / (46 * std::max<std::size_t>(1, count) - 4));
			auto span = (46 * count - 4) * fit;
			constexpr Color ink{0x47ffffff};
			return VStack()
			{
				HStack({.spacing = 4})
				{
					ForEachIndex(count, [&](auto slot) { return PartSlot{.part = reward.parts[slot]}; });
				}
				.layoutScale(fit);
				if (reward.set_price.value_or(0) > 0)
				{
					VStack()
					{
						HStack()
						{
							Rectangle{}.fill(ink).frame({.width = 2, .height = 6});
							Spacer();
							Rectangle{}.fill(ink).frame({.width = 2, .height = 6});
						}
						.width(span);
						Rectangle{}.fill(ink).frame({.width = span, .height = 2});
						Rectangle{}.fill(ink).frame({.width = 2, .height = 4});
						balance(Icon::platinum, number(reward.set_price), 17).height(22);
					}
					.padding({.top = 3});
				}
			};
		}

		auto prices() const
		{
			auto spread = std::min(206., width - 20);
			return Group()
			{
				if (!reward.platinum && !reward.ducats)
				{
					Text("No market listing").font(14).foregroundStyle(muted);
				}
				else
				{
					HStack()
					{
						HStack({.spacing = 3})
						{
							Text(number(reward.platinum)).font(19);
							icon(Icon::platinum, 28);
						};
						Spacer();
						if (reward.vaulted)
						{
							icon(Icon::vaulted, 24)
								.frame({.width = 36, .height = 30})
								.background({0xff4b5377}, {.cornerRadius = 12});
						}
						Spacer();
						HStack({.spacing = 3})
						{
							Text(number(reward.ducats)).font(19);
							icon(Icon::ducats, 30);
						};
					}
					.width(spread);
				}
			};
		}

		auto body() const
		{
			auto state = !reward.crafted ? "-" : *reward.crafted ? "Crafted" : "Not crafted";
			auto fill = !reward.crafted ? Color{0xff393e4e} : *reward.crafted ? Color{0xff335242} : Color{0xff534175};
			auto bar = (width - 12) * .8;
			return VStack()
			{
				Text(reward.name)
					.font(18)
					.minimumScaleFactor(2. / 3.)
					.frame({.width = width - 20, .height = 62})
					.clipped();
				prices().frame({.width = width - 12, .height = 46});
				HStack()
				{
					ZStack(Alignment::trailing)
					{
						Text(state)
							.font(16)
							.frame({.width = bar * 5 / 7, .height = 27})
							.background(fill, {.cornerRadius = 13});
						Rectangle{}.fill(fill).frame({.width = 13, .height = 27});
					};
					Text(reward.stock.empty() ? "--" : reward.stock)
						.font(16)
						.frame({.width = bar * 2 / 7, .height = 27});
				}
				.background({0xff171d2d}, {.cornerRadius = 14}).height(47);
				Group()
				{
					if (!reward.parts.empty())
					{
						parts();
					}
				}
				.frame({.width = width - 12, .height = 89});
			}
			.frame({.width = width, .height = 256})
				.clipped()
				.background(reward.best ? Color{0xff313a58} : card, {.cornerRadius = 16})
				.border(reward.best ? Color{0xffaeb9d3} : Color{}, {.width = 2, .cornerRadius = 16});
		}
	};
} // namespace retinue::wf::views
