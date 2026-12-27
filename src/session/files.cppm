module;
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <unistd.h>

export module retinue.files;
import retinue.loop;
export namespace retinue::files
{
	bool publish(std::string const& path, std::string_view bytes)
	{
		auto tmp = path + ".XXXXXX";
		int fd = ::mkostemp(tmp.data(), O_CLOEXEC);
		if (fd < 0) return false;
		while (!bytes.empty())
		{
			auto n = ::write(fd, bytes.data(), bytes.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) break;
			bytes.remove_prefix(std::size_t(n));
		}
		if (!::close(fd) && bytes.empty() && !::rename(tmp.c_str(), path.c_str())) return true;
		::unlink(tmp.c_str());
		return false;
	}

	Result<std::string> read(int fd, std::size_t limit)
	{
		std::string bytes;
		std::array<char, 65536> buffer;
		for (;;)
		{
			auto n = ::read(fd, buffer.data(), buffer.size());
			if (n < 0 && errno == EINTR) continue;
			if (n < 0) return fail(Errc::io, "read file", errno);
			if (n == 0) return bytes;
			if (std::size_t(n) > limit - bytes.size()) return fail(Errc::invalid, "file exceeds byte limit");
			bytes.append(buffer.data(), n);
		}
	}

	Result<std::string> read(std::filesystem::path const& file, std::size_t limit)
	{
		session::Fd fd(::open(file.c_str(), O_RDONLY | O_CLOEXEC));
		if (fd.get() < 0) return fail(Errc::io, "open file", errno);
		return read(fd.get(), limit);
	}
} // namespace retinue::files
