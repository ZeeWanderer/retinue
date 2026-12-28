module;

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

export module retinue.warframe.controls_p;

export namespace retinue::warframe::controls
{
	using Path = std::span<char const* const>;
	inline constexpr std::array equip{"Upgrader", "Main", "EquipBtn"};
	inline constexpr std::array reward{"RewardList", "Item", "ItemName"};
	inline constexpr std::array kiosk{"TitleBar", "Title", "Label"};
	inline constexpr std::array item{"Popup", "Title"};
	inline constexpr std::array panel{"Popup", "TitleBg"};
	inline constexpr std::array tags{"Popup", "TagContainer"};
	// The package declares the first tag; live popups can have more than one.
	inline constexpr std::array price{tags[0], tags[1], "Tag1", "Label"};
	inline constexpr std::array live_price{tags[0], tags[1], price.back()};

	// Only for semantic labels. Inspect's raw object output preserves the source.
	std::string plain(std::optional<std::string> const& html)
	{
		using namespace std::string_view_literals;
		if (!html) return {};
		constexpr std::pair<std::string_view, char> entities[] = {
			{"&nbsp;", ' '}, {"&apos;", '\''}, {"&quot;", '"'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}};
		std::string_view rest = *html;
		std::string text;
		bool gap = false;
		while (!rest.empty())
		{
			if (rest.front() == '<')
			{
				auto end = rest.find('>');
				if (end == rest.npos) return {};
				rest.remove_prefix(end + 1);
				continue;
			}
			char c = rest.front();
			unsigned size = 1;
			if (c == '&')
			{
				for (auto [code, value] : entities)
					if (rest.starts_with(code))
					{
						c = value;
						size = code.size();
						break;
					}
			}
			else if (rest.starts_with("\xc2\xa0"))
			{
				c = ' ';
				size = 2;
			}
			rest.remove_prefix(size);
			if (" \t\r\n\f\v"sv.contains(c))
			{
				gap = !text.empty();
				continue;
			}
			if (gap) text += ' ';
			gap = false;
			text += c;
		}
		return text;
	}
} // namespace retinue::warframe::controls
