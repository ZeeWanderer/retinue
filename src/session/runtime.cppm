module;

#include <cerrno>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

export module retinue.runtime;
import retinue.loop;

namespace retinue::session
{
	namespace
	{
		namespace fs = std::filesystem;

		bool private_directory(int fd)
		{
			struct stat info{};
			return !::fstat(fd, &info) && info.st_uid == ::geteuid() && (info.st_mode & 0777) == 0700;
		}
	} // namespace

	export fs::path runtime_root()
	{
		auto* xdg = std::getenv("XDG_RUNTIME_DIR");
		if (xdg && xdg[0] == '/') return fs::path(xdg) / "retinue";
		return fs::path("/tmp") / ("retinue-" + std::to_string(::getuid()));
	}

	// Open every component relative to its parent. Do not follow links or
	// repair permissions on an existing directory belonging to someone else.
	export Result<fs::path> game_runtime(char const* game)
	{
		auto root = runtime_root();
		constexpr int flags = O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW | O_PATH;
		Fd here(::open("/", flags));
		for (auto const& component : root.parent_path().relative_path())
		{
			here = Fd(::openat(here.get(), component.c_str(), flags));
			if (here.get() < 0) return fail(Errc::io, "open runtime parent", errno);
		}
		if (root.filename() == "retinue" && !private_directory(here.get()))
			return fail(Errc::invalid, "XDG runtime directory must be private");
		auto target = root / "games" / game;
		for (auto const& part : {root.filename(), fs::path("games"), fs::path(game)})
		{
			if (!part.has_filename() || part.has_parent_path() || part == "." || part == "..")
				return fail(Errc::invalid, "invalid runtime directory name");
			if (::mkdirat(here.get(), part.c_str(), 0700) && errno != EEXIST)
				return fail(Errc::io, "create runtime directory", errno);
			here = Fd(::openat(here.get(), part.c_str(), flags));
			if (!private_directory(here.get())) return fail(Errc::invalid, "expected private runtime directory");
		}
		return target;
	}
} // namespace retinue::session
