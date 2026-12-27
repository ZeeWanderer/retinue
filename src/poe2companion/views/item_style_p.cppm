module;
#include <format>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.overlay:item_style_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct Rarity
	{
		std::string name;
		Color color;
	};
	inline Color property_color(unsigned kind)
	{
		switch (kind)
		{
		case 1:
		case 8: return blue;
		case 2:
		case 27: return {0xffd20000};
		case 4: return {0xff960000};
		case 5: return {0xff366492};
		case 6: return {0xffffd700};
		case 7: return {0xffd02090};
		case 9: return {0xffffff77};
		case 10: return {0xffaf6025};
		case 18: return {0xffaa9e82};
		default: return {0xffffffff};
		}
	}
	inline Rarity style(std::string const& label)
	{
		if (label == "Rare") return {"rare", {0xffffff77}};
		if (label == "Unique") return {"unique", {0xffaf6025}};
		if (label == "Magic") return {"magic", blue};
		if (label == "Currency") return {"currency", {0xffaa9e82}};
		if (label == "Gem") return {"gem", {0xff1ba29b}};
		if (label == "Quest") return {"quest", {0xff4ae63a}};
		return {"normal", {0xffc8c8c8}};
	}

	inline std::string modifier_hint(trade::Modifier const& row, bool rail)
	{
		if (!rail) return {};
		if (row.resolution == "ambiguous") return "Multiple trade stats match this modifier";
		if (row.resolution == "unsupported_filter") return "This modifier cannot be filtered automatically";
		if (row.resolution != "resolved" || row.id.empty()) return "No matching trade stat";
		std::string ranges;
		for (auto& roll : row.rolls)
		{
			if (roll.min == roll.max) continue;
			if (!ranges.empty()) ranges += ", ";
			bool inverse = roll.max <= 0 && row.text.contains(" reduced ");
			ranges += inverse ? std::format("{}-{}", -roll.max, -roll.min) : std::format("{}-{}", roll.min, roll.max);
		}
		return ranges.empty() ? ranges : "Range: " + ranges;
	}

	inline trade::Item const& shown_item(Trade const& trade, std::optional<unsigned> index)
	{
		if (index && trade.results && *index < trade.results->listings.size())
			return trade.results->listings[*index].item;
		return *trade.item;
	}

	inline trade::Property requirement_summary(trade::Item const& item)
	{
		trade::Property summary;
		for (auto& part : item.requirements)
		{
			if (!summary.text.empty()) summary.text += ", ";
			auto start = summary.text.size();
			for (auto span : part.values) summary.values.emplace_back(start + span.start, start + span.end, span.kind);
			summary.text += part.text;
		}
		return summary;
	}
} // namespace retinue::poe2::companion::views
