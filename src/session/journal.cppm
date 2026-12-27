module;
#include <cerrno>
#include <cstdio>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

export module retinue.journal;
import retinue.loop;

namespace retinue::journal
{
	namespace fs = std::filesystem;

	export inline constexpr std::size_t limit = 1u << 20;
	export enum class Rotation
	{
		one,
		two
	};

	export Result<bool> append(fs::path const& path, Rotation rotation, std::string_view bytes)
	{
		std::error_code ec;
		auto parent = path.parent_path();
		if (!parent.empty())
		{
			if (fs::create_directories(parent, ec) && ::chmod(parent.c_str(), 0700))
				return fail(Errc::io, "protect event log directory", errno);
			if (ec) return fail(Errc::io, "create event log directory", unsigned(ec.value()));
		}
		auto open = [&]() -> Result<session::Fd>
		{
			session::Fd fd(
				::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600));
			struct stat st{};
			if (fd.get() < 0 || ::fstat(fd.get(), &st)) return fail(Errc::io, "open event log", errno);
			if (!S_ISREG(st.st_mode) || st.st_uid != ::geteuid() || st.st_nlink != 1)
				return fail(Errc::invalid, "invalid event log");
			if ((st.st_mode & 077) && ::fchmod(fd.get(), 0600)) return fail(Errc::io, "protect event log", errno);
			return fd;
		};
		auto fd = open();
		if (!fd) return std::unexpected(fd.error());
		auto size = ::lseek(fd->get(), 0, SEEK_END);
		if (size < 0) return fail(Errc::io, "measure event log", errno);
		if (bytes.size() > limit) return fail(Errc::invalid, "event batch too large");
		if (size + bytes.size() > limit)
		{
			auto archive = path.native() + ".1";
			if (rotation == Rotation::two)
			{
				auto previous = path.native() + ".0";
				if (::rename(previous.c_str(), archive.c_str()) && errno != ENOENT)
					return fail(Errc::io, "rotate event archive", errno);
				archive = std::move(previous);
			}
			if (::rename(path.c_str(), archive.c_str())) return fail(Errc::io, "rotate event log", errno);
			fd = open();
			if (!fd) return std::unexpected(fd.error());
		}
		while (!bytes.empty())
		{
			auto n = ::write(fd->get(), bytes.data(), bytes.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "write event log", errno);
			bytes.remove_prefix(n);
		}
		return true;
	}
} // namespace retinue::journal
