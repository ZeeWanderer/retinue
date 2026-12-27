module;

#include <array>
#include <string_view>

export module retinue.warframe.builds;

export namespace retinue::warframe
{
	struct Build
	{
		std::string_view id;
		std::string_view sha256;
	};
	inline constexpr std::array recorded{
		Build{"d01b5cb5cff5", "d01b5cb5cff51afc5ffb7d3af051674aafa84000bee764780ff71d9d073cad93"}};

	constexpr Build const* resolve(std::string_view identity)
	{
		for (auto& build : recorded)
			if (build.id == identity || build.sha256 == identity) return &build;
		return nullptr;
	}
} // namespace retinue::warframe
