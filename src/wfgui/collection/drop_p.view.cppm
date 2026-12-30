module;
#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

module retinue.wfgui.app:drop_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Drop : View
	{
		service::RelicSelection::Reward reward;
		ui::ImageResource picture;
		bool observed{};
		bool highlighted{};
		bool favorite{};

		std::string reward_help() const
		{
			auto help = std::format("{} - {:.2f}%", reward.name, reward.chance);
			if (!reward.rarity.empty()) help += " - " + reward.rarity;
			if (!reward.forma)
			{
				if (reward.platinum) help += std::format(" - {} platinum", *reward.platinum);
				help += std::format(" - {} ducats", reward.ducats);
				if (observed)
				{
					if (reward.required) help += std::format(" - {}/{} parts", reward.owned, *reward.required);
					else help += std::format(" - {} owned", reward.owned);
				}
				if (reward.equipment_complete == true) help += " - Owned or mastered";
			}
			return help;
		}

		auto body() const
		{
			auto w = app();
			auto target = ItemTarget{reward.item, reward.name, reward.slug};
			Button([w, target] { w->prices(target); })
			{
				ZStack()
				{
					if (reward.forma)
					{
						material_icon(icon("warframe/forma", 33), 37, false);
					}
					else
					{
						material(picture, 37, observed && reward.owned > 0);
					}
				}
				.border(highlighted ? gold : Color{0}, {.width = 2, .cornerRadius = 18.5})
					.overlay(Alignment::topTrailing)
				{
					if (favorite)
					{
						icon("ui/favorite_active", 14);
					}
				}
				.overlay(Alignment::bottomLeading)
				{
					if (reward.equipment_complete == true)
					{
						icon("warframe/owned", 15).background({0xd0101623}, {.cornerRadius = 8});
					}
				};
			}
			.onContextMenu([w, target](Rect box) { w->popup(target, box); })
				.buttonStyle(Tint{.radius = 18.5})
				.help(reward_help());
		}
	};
} // namespace retinue::wfgui::views
