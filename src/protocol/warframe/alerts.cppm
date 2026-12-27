module;
#include <algorithm>
#include <string>
#include <string_view>

export module retinue.protocol.warframe.alerts;
import retinue.protocol.warframe.world;

namespace retinue::service
{
	// Match the saved provider spellings without allocating lowercase copies for
	// each pair of mission and rule. A location can be part of a node label.
	export bool matches(Fissure const& item, FissureFilter const& filter)
	{
		using Text = std::string_view;
		auto same = [](char a, char b)
		{
			auto lower = [](char c)
			{
				return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : int(c);
			};
			return lower(a) == lower(b);
		};
		auto equal = [&](Text a, Text b)
		{
			return std::ranges::equal(a, b, same);
		};
		auto exact = [&](Text field, Text value)
		{
			return equal(field, "all") || equal(field, value);
		};
		if (!exact(filter.type, item.tier) || !exact(filter.mode, item.mission)) return false;
		Text location = filter.location, node = item.node;
		if (!equal(location, "all") && !location.empty() && std::ranges::search(node, location, same).empty())
			return false;
		Text steel = filter.steel_path;
		return equal(steel, "all") || (item.hard ? equal(steel, "steelpath") || equal(steel, "steel") ||
													   equal(steel, "hard") || equal(steel, "yes") :
												   equal(steel, "normal") || equal(steel, "no"));
	}
} // namespace retinue::service
