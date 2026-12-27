module;
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <vector>

export module retinue.locations;
import retinue.paths;

export namespace retinue::session
{
	struct ManagedPath
	{
		std::string_view kind;
		std::filesystem::path path;
	};

	std::filesystem::path companion_journal(Paths const& roots)
	{
		return roots.state / "games/warframe/companion.log";
	}

	std::filesystem::path companion_log(Paths const& roots)
	{
		if (auto env = std::getenv("WFCOMPANION_LOG"); env && *env) return env;
		return companion_journal(roots);
	}

	std::filesystem::path launch_receipt(Paths const& roots, std::string_view game)
	{
		return roots.config / "games" / game / "companion-steam.term";
	}

	// Describe configured locations, including those that do not exist yet.
	// A report must not start the service or require the client to be installed.
	inline constexpr std::string_view owners[] = {
		"retinue", "retinue-daemon", "warframe", "wfcompanion", "wfgui", "poe2companion", "arccompanion"};

	std::vector<ManagedPath> locations(Paths const& roots, std::string_view owner, std::filesystem::path socket)
	{
		auto config = roots.config / "games/warframe";
		auto cache = roots.cache / "games";
		if (owner == "retinue") return {{"runtime", socket}, {"data", roots.data / "daemon/state.db"}};
		if (owner == "retinue-daemon")
			return {{"config", roots.config.parent_path() / "systemd/user/retinue-daemon.socket"},
				{"config", roots.config.parent_path() / "systemd/user/retinue-daemon.service"},
				{"data", roots.data / "daemon"}, {"state", roots.state}, {"runtime", socket},
				{"cache", cache / "artwork"}, {"cache", cache / "warframe"}, {"cache", cache / "poe2"}};
		if (owner == "warframe")
			return {{"config", config}, {"config", launch_receipt(roots, "warframe")},
				{"data", roots.data / "games/warframe"}, {"state", roots.state / "games/warframe"},
				{"cache", cache / "warframe"}, {"cache", cache / "warframe/inventory.pb"}};
		if (owner == "wfcompanion")
		{
			auto* captures = std::getenv("WFCOMPANION_CAPTURE_DIR");
			auto state = companion_journal(roots).parent_path();
			std::vector<ManagedPath> paths{
				{"cache", captures && *captures ? std::filesystem::path(captures) : cache / "warframe/captures"},
				{"state", state}, {"runtime", socket.parent_path()}, {"runtime", roots.runtime / "games/warframe"},
				{"data", roots.applications}};
			if (auto copy = companion_log(roots).parent_path(); copy != state) paths.push_back({"state", copy});
			return paths;
		}
		if (owner == "wfgui")
			return {{"config", config / "gui.json"}, {"cache", cache / "warframe/thumbnails"},
				{"data", roots.applications / "wfgui.desktop"},
				{"data", roots.applications.parent_path() / "icons/hicolor/scalable/apps/wfgui.svg"},
				{"runtime", socket}};
		if (owner == "poe2companion")
			return {{"config", roots.config / "games/poe2/companion"}, {"config", launch_receipt(roots, "poe2")}};
		return {};
	}
} // namespace retinue::session
