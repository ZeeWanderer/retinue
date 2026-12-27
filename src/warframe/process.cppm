module;

#include <array>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>

export module retinue.warframe.process;
export import retinue.installation;

namespace retinue::warframe
{
	namespace
	{
		constexpr std::array names{"Warframe.x64.exe"};

		std::string lower(std::string_view text)
		{
			std::string result(text);
			for (auto& c : result)
				if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
			return result;
		}

		session::Role classify(std::string_view path, std::string_view arguments)
		{
			auto base = lower(path.substr(path.find_last_of("/\\") + 1));
			if (base == "warframe.x64.exe" || base == "warframe.x64") return session::Role::game;
			if (base == "launcher.exe" && lower(path).contains("warframe") && !lower(arguments).contains("--type="))
				return session::Role::launcher;
			return session::Role::unrelated;
		}

		bool accept(std::string_view path)
		{
			return lower(path.substr(path.rfind('/') + 1)) == "warframe.x64.exe";
		}
	} // namespace

	export session::GamePolicy policy()
	{
		return {classify, accept, true};
	}
	export session::Distribution distribution()
	{
		return {"warframe", 230410, names};
	}

	export Result<session::FileIdentity> current_executable()
	{
		auto state = session::discover(policy());
		if (!state) return std::unexpected(state.error());
		if (!state->game) return fail(Errc::invalid, "offline script decoding requires --adapter or --profile");
		return session::fingerprint(*state->game);
	}
} // namespace retinue::warframe
