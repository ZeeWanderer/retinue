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

module retinue.wfgui.app:mod_card_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	inline auto texture(std::string const& name)
	{
		auto& icons = app()->resources.icons;
		auto entry = icons.find(name);
		return entry == icons.end() ? Image(session::Picture{}) : Image(entry->second);
	}

	inline std::string lowercase(std::string text)
	{
		for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
		return text;
	}

	inline std::string polarity_icon(std::string name)
	{
		if (name == "omni") return "polarities/universal";
		if (name == "umbral") return "polarities/umbra";
		return "polarities/" + name;
	}

	struct ModFrame
	{
		std::string rim, back, side, tab;
		bool extended;
		Color accent;
	};
	inline ModFrame frame_for(SavedMember::Mod const& mod)
	{
		auto variant = lowercase(mod.variant);
		if (variant == "galvanized") return {"Galvanized", "Legendary", "Legendary", "Legendary", true, {0xffdfdfdf}};
		if (variant == "amalgam") return {"Amalgam", "Amalgam", "Legendary", "Legendary", true, {0xffdfdfdf}};
		if (variant == "riven") return {"Omega", "Silver", "Omega", "Riven", true, {0xffa783c8}};
		auto rarity = lowercase(mod.rarity);
		if (rarity == "legendary") return {"Legendary", "Legendary", "Legendary", "Legendary", false, {0xffdfdfdf}};
		if (rarity == "rare") return {"Gold", "Gold", "Gold", "Gold", false, {0xffffdd8b}};
		if (rarity == "uncommon") return {"Silver", "Silver", "Silver", "Silver", false, {0xffe4ecf0}};
		return {"Bronze", "Bronze", "Bronze", "Bronze", false, {0xffc79989}};
	}

	struct CardIllustration
	{
		CardTarget target;
		double amount;

		Size operator()(GraphicsContext& context) const
		{
			auto& mod = target.mod;
			auto& icons = app()->resources.icons;
			auto frame = frame_for(mod);
			bool galvanized = frame.rim == "Galvanized";
			bool legendary = frame.rim == "Legendary";
			auto mix = [t = amount](double a, double b)
			{
				return a + t * (b - a);
			};
			auto fade = [](Color color, double t)
			{
				return Color{(color.argb & 0xffffff) | (std::uint32_t((color.argb >> 24) * t) << 24)};
			};
			auto part =
				[&](std::string const& family, std::string_view suffix, Rect rect, std::optional<Rect> clip = {})
			{
				auto it = icons.find("mod-frames/" + family + std::string(suffix));
				if (it != icons.end()) context.draw(it->second, rect, clip);
			};
			auto centered = [&](GraphicsContext::ResolvedText const& line, double y, Color color, bool shadow = true,
								std::optional<Rect> clip = {})
			{
				auto x = 100 - line.size.width / 2;
				if (shadow) context.draw(line, {x + 1, y + 1}, {color.argb & 0xff000000}, clip);
				context.draw(line, {x, y}, color, clip);
			};

			// Keep the caps at their natural aspect. Text consumes spare artwork
			// first, then extends only the middle of the frame.
			auto title = context.resolve(mod.name, {17}, galvanized ? 150 : 159, HorizontalAlignment::center);
			auto effects =
				context.resolve(amount > 0 ? mod.effects : std::string_view{}, {13}, 159, HorizontalAlignment::center);
			double footer = frame.extended || legendary ? 61 : 56;
			double copy = title.size.height + (effects.glyphs ? 2.5 + effects.size.height : 0.);
			double art_min = galvanized ? 80 : frame.extended ? 68 : 44;
			double expanded = std::max(260., art_min + copy + footer);
			double height = mix(90, expanded);
			double top = 10;
			double bottom = top + height;
			double title_y = top + mix(46 - title.size.height / 2, expanded - footer - copy);
			double inset = frame.extended ? 13 : 8;
			double width = 200 - 2 * inset;
			Rect panel{inset, top, width, height - (legendary ? 15 : 20)};
			context.fill(panel, {0xff0a0d10});
			part(frame.back, "Background", {inset, top + (panel.height - width * 2) / 2, width, width * 2}, panel);

			double art_width = width - 10;
			double reveal = mix(legendary ? 72 : 67, std::min(art_width, expanded - footer - copy - 7));
			Rect artwork{inset + 5, top + 3, art_width, reveal};
			if (context.draw(target.art, {artwork.x, artwork.y, art_width, art_width}, artwork))
				context.fill(artwork, fade({0x93050910}, 1 - amount));
			double side = frame.extended ? 15 : legendary ? 11 : 10;
			if (amount > 0)
			{
				double y = top + (frame.extended ? 21 : legendary ? 11 : 24);
				for (auto x : {side, 192 - side}) part(frame.side, "SideLight", {x, y, 8, bottom - y - 38});
			}
			centered(title, title_y, {0xffffffff});
			double visibility = std::clamp((amount - .2) / .8, 0., 1.);
			if (effects.glyphs && visibility > 0)
				centered(effects, title_y + title.size.height + 2.5, fade(frame.accent, visibility), true,
					Rect{inset, top, width, height - footer + 2});

			double cap = galvanized ? 200 : 184;
			double cap_height = galvanized ? cap * 131 / 292 : frame.extended ? cap * 117 / 281 : cap / 4;
			part(frame.rim, "FrameTop", {100 - cap / 2, 0, cap, cap_height});
			auto foot = frame.extended ? 5 * amount : 0.;
			double y = bottom - 80 - foot;
			part(frame.rim, "FrameBottom",
				{frame.extended ? 0. : 8., y, frame.extended ? 200. : 184., frame.extended ? 200. * 120 / 292 : 92.},
				Rect{0, y, 200, frame.extended ? 85. : 80.});

			if (visibility > 0 && !mod.compatibility.empty())
			{
				auto label = mod.compatibility;
				for (auto& c : label) c = char(std::toupper(static_cast<unsigned char>(c)));
				auto text = context.resolve(label, {12, 1});
				if (text.size.width > 130) text = context.resolve(label, {12 * 130 / text.size.width, 1});
				double tab = bottom - (frame.extended ? 54 : 49);
				part(frame.tab, "LowerTab", {23, tab, 154, 20});
				centered(text, tab + (20 - text.size.height) / 2, fade(frame.accent, visibility), false);
			}
			auto polarity = lowercase(mod.polarity);
			auto slot = lowercase(target.slot_polarity);
			bool symbol = !polarity.empty() && polarity != "none";
			if (mod.cost || symbol)
			{
				auto tint = frame.accent;
				if (symbol && !slot.empty() && slot != "none")
					tint = polarity_icon(slot) == polarity_icon(polarity) || slot == "omni" || slot == "universal" ?
					           Color{0xff68ce5f} :
					           Color{0xfff73533};
				auto cost = context.resolve(mod.cost ? std::to_string(*mod.cost) : std::string{}, {12, 1});
				double right = 192 - (galvanized ? 13 : frame.rim == "Omega" ? 15 : frame.extended ? 10 : 4);
				double left = right - cost.size.width - (symbol ? 24 : 10);
				double at = top + (galvanized ? 11 : 8);
				paint::Path badge;
				badge.move(right, at)
					.line(left + 7, at)
					.line(left, at + 7.5)
					.line(left + 7, at + 15)
					.line(right, at + 15);
				context.fill(badge, {0xaa000000});
				context.stroke(badge, frame.accent, 1);
				context.draw(cost, {left + 8, at + (15 - cost.size.height) / 2}, tint);
				if (auto mark = icons.find(polarity_icon(polarity)); symbol && mark != icons.end())
					context.draw(mark->second, {right - 14, at + 1, 12, 12});
			}
			auto dots = std::min(10u, mod.limit.value_or(mod.rank.value_or(0)));
			auto rank = mod.rank.value_or(0);
			auto baseline = bottom - (frame.extended ? foot : 2.) - (frame.rim == "Omega" ? 3 : 0) - 8;
			if (dots && rank >= dots) context.fill({41.5, baseline - .5, 117, 1}, {0xbba6e6ff});
			paint::Path earned, remaining;
			for (unsigned i = 0; i < dots; ++i)
			{
				auto x = 100 - 4. * dots + 4 + 8 * i;
				(i < rank ? earned : remaining)
					.move(x, baseline - 3.5)
					.line(x + 1, baseline - 1)
					.line(x + 3.5, baseline - 1)
					.line(x + 1.5, baseline + .6)
					.line(x + 2.2, baseline + 3)
					.line(x, baseline + 1.5)
					.line(x - 2.2, baseline + 3)
					.line(x - 1.5, baseline + .6)
					.line(x - 3.5, baseline - 1)
					.line(x - 1, baseline - 1)
					.close();
			}
			if (!earned.empty()) context.fill(std::move(earned), {0xffa6e6ff});
			if (!remaining.empty()) context.fill(std::move(remaining), {0xff525252});
			return {200, bottom + (frame.extended ? 5 - foot : 0)};
		}
	};

	struct ModCard : View
	{
		CardTarget target;
		double amount, available;

		auto body() const
		{
			auto scroll = ui::state<"card">([] { return Scroll{}; })();
			return ZStack()
			{
				if (available > 0)
				{
					ScrollView({.limit = {200, available}, .track = 0, .fit = ScrollFit::overflow}, scroll)
					{
						Canvas(CardIllustration{target, amount});
					};
				}
				else
				{
					Canvas(CardIllustration{target, amount});
				}
			};
		}
	};
} // namespace retinue::wfgui::views
