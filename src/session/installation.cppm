module;

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

export module retinue.installation;
export import retinue.game;

namespace retinue::session
{
	namespace fs = std::filesystem;

	export struct Distribution
	{
		char const* id;
		unsigned steam_app;
		std::span<char const* const> names;
	};

	export struct Location
	{
		char const* source;
		fs::path file;
	};

	export enum class Storage
	{
		state,
		cache
	};

	export fs::path directory(Distribution game, Storage kind)
	{
		fs::path root;
		bool cache = kind == Storage::cache;
		if (auto base = std::getenv(cache ? "XDG_CACHE_HOME" : "XDG_STATE_HOME"); base && *base == '/')
		{
			root = base;
		}
		else if (auto home = std::getenv("HOME"); home && *home == '/')
		{
			root = fs::path(home) / (cache ? ".cache" : ".local/state");
		}
		else return {};
		return root / "retinue/games" / game.id;
	}

	namespace
	{
		std::optional<fs::path> remembered(Distribution game)
		{
			auto root = directory(game, Storage::state);
			if (root.empty()) return {};
			Fd input(::open((root / "last-executable").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
			struct stat info{};
			if (input.get() < 0 || ::fstat(input.get(), &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
				info.st_size > 4096)
				return {};
			std::array<char, 4097> raw;
			auto n = ::read(input.get(), raw.data(), raw.size());
			if (n != info.st_size || std::string_view(raw.data(), n).contains('\0')) return {};
			return fs::path(raw.data(), raw.data() + n);
		}
	} // namespace

	export Result<Location> locate(Distribution game, fs::path const& path, fs::path const& hint = {})
	{
		if (!path.empty()) return Location{"explicit", path};

		std::error_code ec;
		auto matches = [&](fs::path const& candidate)
		{
			return candidate.is_absolute() &&
			       std::ranges::any_of(
					   game.names, [&](auto name) { return !::strcasecmp(name, candidate.filename().c_str()); }) &&
			       fs::is_regular_file(candidate, ec);
		};
		if (auto last = remembered(game); last && matches(*last)) return Location{"remembered", *last};
		if (matches(hint)) return Location{"metadata", hint};

		std::set<fs::path> paths;
		auto roots = installations(game.steam_app);
		if (roots)
		{
			for (auto const& root : *roots)
			{
				for (auto name : game.names)
				{
					auto file = fs::canonical(fs::path(root) / name, ec);
					if (!ec && fs::is_regular_file(file, ec)) paths.insert(file);
				}
			}
		}
		if (paths.empty()) return fail(Errc::io, "game executable not found");
		if (paths.size() > 1)
			return fail(
				Errc::invalid, "multiple Steam installations; launch the game with its companion to select one");
		return Location{"steam", *paths.begin()};
	}
} // namespace retinue::session
