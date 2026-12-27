module;

#include <array>
#include <span>
#include <string_view>

export module retinue.poe2.process;
export import retinue.installation;

namespace retinue::poe2
{
	namespace
	{
		constexpr std::array names{"PathOfExileSteam.exe", "PathOfExile.exe"};

		bool game_name(std::string_view path)
		{
			auto name = path.substr(path.find_last_of("/\\") + 1);
			return name == names[0] || name == names[1];
		}

		session::Role classify(std::string_view executable, std::string_view)
		{
			return game_name(executable) ? session::Role::game : session::Role::unrelated;
		}

		// Both games use the same executable names. Only a mapped sequel image
		// identifies a session; a command-line argument is not sufficient evidence.
		bool accept(std::string_view path)
		{
			if (!game_name(path)) return false;
			auto folder = path.substr(0, path.rfind('/'));
			return folder.ends_with("/Path of Exile 2");
		}
	} // namespace

	export session::GamePolicy policy()
	{
		return {classify, accept, false};
	}
	export session::Distribution distribution()
	{
		return {"poe2", 2694490, names};
	}
} // namespace retinue::poe2
