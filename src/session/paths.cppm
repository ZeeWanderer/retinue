module;

#include <cstdlib>
#include <filesystem>
#include <pwd.h>
#include <unistd.h>
#include <vector>

export module retinue.paths;
import retinue.result;
import retinue.runtime;

export namespace retinue::session
{
	struct Paths
	{
		std::filesystem::path config, data, state, cache, runtime, applications;

		static Result<Paths> discover()
		{
			namespace fs = std::filesystem;
			fs::path home;
			if (auto* value = std::getenv("HOME"); value && *value == '/') home = value;
			else
			{
				std::vector<char> bytes(16384);
				struct passwd user{}, *result{};
				if (::getpwuid_r(::geteuid(), &user, bytes.data(), bytes.size(), &result) || !result || !user.pw_dir)
					return fail(Errc::io, "resolve home directory");
				home = user.pw_dir;
			}
			auto base = [&](char const* key, char const* subdir)
			{
				auto* path = std::getenv(key);
				return path && *path == '/' ? fs::path(path) : home / subdir;
			};
			auto share = base("XDG_DATA_HOME", ".local/share");
			return Paths{base("XDG_CONFIG_HOME", ".config") / "retinue", share / "retinue",
				base("XDG_STATE_HOME", ".local/state") / "retinue", base("XDG_CACHE_HOME", ".cache") / "retinue",
				runtime_root(), share / "applications"};
		}
	};
} // namespace retinue::session
