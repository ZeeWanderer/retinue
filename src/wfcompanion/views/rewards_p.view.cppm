module;
#include <chrono>
#include <memory>
#include <string>
#include <utility>

module retinue.wf.overlay:rewards_p;
import :model;
import :style_p;
import :pulse_p;
import :reward_card_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct Rewards : View
	{
		Panel data;
		double inner;
		[[retinue::Binding]] bool interactive;
		bool operator==(Rewards const&) const = default;

		auto cards() const
		{
			auto count = data->rewards.size();
			auto width = (inner - 14 - 7 * (count == 4 ? 3 : 0)) / 4;
			return HStack({.spacing = 7})
			{
				ForEachIndex(
					count, [&](auto slot) { return RewardCard{.reward = data->rewards[slot], .width = width}; });
			};
		}

		auto body() const
		{
			bool ready = data->kind == RelicPanel::Kind::rewards;
			return VStack()
			{
				ZStack()
				{
					if (ready)
					{
						cards();
					}
					if (data->kind == RelicPanel::Kind::loading)
					{
						TimelineView(AnimationSchedule{std::chrono::milliseconds{16}},
							[](auto elapsed) { return Pulse{.seconds = elapsed.count()}; });
					}
					Text(data->message).font(20).foregroundStyle(muted);
				}
				.frame({.width = inner, .height = 270});
				ZStack()
				{
					Rectangle{}
						.fill(footer)
						.frame({.width = inner, .height = 30})
						.frame({.width = inner, .height = 51, .alignment = Alignment::topLeading});
					if (ready)
					{
						instructions(interactive).font(17);
					}
					HStack({.spacing = 12})
					{
						if (ready)
						{
							Text("wfcompanion").font(17);
						}
						Spacer();
						if (!data->platinum.empty())
						{
							balance(Icon::platinum, data->platinum, 18);
						}
						if (!data->ducats.empty())
						{
							balance(Icon::ducats, data->ducats, 18);
						}
					}
					.width(inner - 32);
				}
				.frame({.width = inner, .height = 51}).background(footer, {.cornerRadius = 17});
			}
			.padding(2)
				.background(shell, {.cornerRadius = 20})
				.border({0xff585c60}, {.width = 2, .cornerRadius = 20})
				.blocksPointerEvents();
		}
	};
} // namespace retinue::wf::views
