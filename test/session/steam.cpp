#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <doctest/doctest.h>

import retinue.files;
import retinue.launch;
import retinue.test;

namespace
{
	using namespace retinue;
	using namespace retinue::session;
	namespace fs = std::filesystem;
	constexpr auto idle = +[]
	{
		return false;
	};
	constexpr auto active = +[]
	{
		return true;
	};

	struct Profile
	{
		std::optional<std::string> saved;
		fs::path root, config, receipt;
		SteamSetup request;
		Profile()
		{
			if (auto* value = std::getenv("HOME")) saved = value;
			auto path = (fs::temp_directory_path() / "retinue-launch-XXXXXX").string();
			REQUIRE(::mkdtemp(path.data()));
			root = path;
			config = root / ".local/share/Steam/userdata/42/config/localconfig.vdf";
			receipt = root / "settings/companion-steam.term";
			fs::create_directories(config.parent_path());
			fs::create_directories(root / ".steam");
			fs::create_directory_symlink(root / ".local/share/Steam", root / ".steam/steam");
			auto tool = root / "player's bin/wfcompanion";
			fs::create_directories(tool.parent_path());
			fs::create_symlink("/bin/true", tool);
			request = {230410, tool.string(), receipt.string(), {}, false, false};
			REQUIRE(::setenv("HOME", path.c_str(), 1) == 0);
		}
		~Profile()
		{
			if (saved) ::setenv("HOME", saved->c_str(), 1);
			else ::unsetenv("HOME");
			std::error_code ec;
			fs::remove_all(root, ec);
		}
		std::string write(std::string field)
		{
			auto data = R"("UserLocalConfigStore" { "software" { "VALVE" { "Steam" { "Apps" {
				"999" { "LaunchOptions" "untouched" } // outside our block
				"230410" {)" +
			            field + R"( "other" "escaped \"} brace" }
			} } } } })";
			std::ofstream(config) << data;
			return data;
		}
		std::string read()
		{
			return test::take(files::read(config, 8192));
		}
	};

	TEST_CASE("Steam setup round trips one field while preserving surrounding edits and launch arguments")
	{
		Profile p;
		for (auto original : {"", " \"LaunchOptions\" \"\"", " \"LaunchOptions\" \"--private-code\"",
				 " \"LaunchOptions\" \"LANG=C gamemoderun %command% --private-code\""})
		{
			auto before = p.write(original);
			REQUIRE(::chmod(p.config.c_str(), 0640) == 0);
			p.request.preview = true;
			CHECK(configure_steam(p.request, active));
			p.request.preview = false;
			CHECK_FALSE(configure_steam(p.request, active));
			CHECK_FALSE(fs::exists(p.receipt));
			CHECK(p.read() == before);
			REQUIRE(configure_steam(p.request, idle));
			CHECK_FALSE(configure_steam(p.request, idle));
			struct stat info{};
			REQUIRE(::stat(p.config.c_str(), &info) == 0);
			CHECK((info.st_mode & 0777) == 0640);
			CHECK_FALSE(test::take(files::read(p.receipt, 4096)).contains("--private-code"));
			auto cmd = test::take(launch_field(p.read(), 230410));
			REQUIRE(cmd);
			REQUIRE(cmd->command);
			CHECK(cmd->command->contains(R"(player'\''s bin/wfcompanion' launch -- %command%)"));
			if (before.contains("gamemoderun")) CHECK(cmd->command->starts_with("LANG=C gamemoderun "));
			std::ofstream(p.config, std::ios::app) << "\n// subsequent change\n";
			p.request.restore = true;
			CHECK_FALSE(configure_steam(p.request, active));
			REQUIRE(configure_steam(p.request, idle));
			CHECK(p.read() == before + "\n// subsequent change\n");
			CHECK_FALSE(fs::exists(p.receipt));
			p.request.restore = false;
		}
	}

	TEST_CASE("Steam refuses a changed value, duplicate app keys and ambiguous accounts")
	{
		Profile p;
		p.write(R"("LaunchOptions" "first" "launchoptions" "second")");
		CHECK_FALSE(configure_steam(p.request, idle));
		auto before = p.write("");
		auto second = p.config.parent_path().parent_path().parent_path() / "43/config/localconfig.vdf";
		fs::create_directories(second.parent_path());
		fs::copy_file(p.config, second);
		CHECK_FALSE(configure_steam(p.request, idle));
		p.request.account = "42";
		REQUIRE(configure_steam(p.request, idle));
		CHECK(test::take(files::read(second, 4096)) == before);
		auto edited = p.write(R"("LaunchOptions" "manual")");
		p.request.restore = true;
		CHECK_FALSE(configure_steam(p.request, idle));
		CHECK(p.read() == edited);
		CHECK(fs::exists(p.receipt));
		p.write("");
		CHECK_FALSE(test::take(configure_steam(p.request, idle)).changed);
		CHECK_FALSE(fs::exists(p.receipt));
	}

	TEST_CASE("A pre-upgrade launch receipt is sufficient without an Erlang runtime")
	{
		using namespace std::literals;
		Profile p;
		p.write(R"("LaunchOptions" "wfcompanion launch -- %command% -old")");
		fs::create_directories(p.receipt.parent_path());
		auto path = p.config.native();
		auto map = "\x83\x74\0\0\0\3"s;
		map += "\x77\6config\x6b"s + char(path.size() >> 8) + char(path.size()) + path;
		map += "\x77\10original\x6d\0\0\0\4-old"s;
		auto installed = "wfcompanion launch -- %command% -old"s;
		map += "\x77\11installed\x6d\0\0\0"s + char(installed.size()) + installed;
		p.request.restore = true;
		std::ofstream(p.receipt) << map.substr(0, map.size() - 1);
		CHECK_FALSE(configure_steam(p.request, idle));
		std::ofstream(p.receipt) << map;
		REQUIRE(configure_steam(p.request, idle));
		CHECK(test::take(launch_field(p.read(), 230410))->command == "-old");
		CHECK_FALSE(fs::exists(p.receipt));
	}
} // namespace
