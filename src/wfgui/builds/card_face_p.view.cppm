module;
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:card_face_p;
import :model;
import :style_p;
import :mod_card_p;
import :arcane_card_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct CardFace : View
	{
		CardTarget target;
		double width, amount = 0, available = 0;
		auto body() const
		{
			auto extent = available * 200 / width;
			return ZStack()
			{
				if (target.mod.arcane)
				{
					ArcaneCard{.target = target, .amount = amount, .available = extent};
				}
				else
				{
					ModCard{.target = target, .amount = amount, .available = extent};
				}
			}
			.layoutScale(width / 200.);
		}
	};
} // namespace retinue::wfgui::views
