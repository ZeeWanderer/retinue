module;

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

export module retinue.daemon.files;
import retinue.loop;

export namespace retinue::service
{
	bool replace_cache(std::string const& path, std::string_view bytes)
	{
		std::error_code error;
		std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
		if (error) return false;
		auto tmp = path + ".XXXXXX";
		int fd = ::mkstemp(tmp.data());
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

	std::string read_regular_at(int dir, std::string const& path, std::size_t limit, struct stat* observed = nullptr)
	{
		session::Fd file(::openat(dir, path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW));
		struct stat st{};
		if (file.get() < 0 || ::fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			std::size_t(st.st_size) > limit)
			return {};
		std::string bytes(st.st_size, '\0');
		for (std::size_t at = 0; at < bytes.size();)
		{
			auto n = ::read(file.get(), bytes.data() + at, bytes.size() - at);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return {};
			at += n;
		}
		char extra;
		if (::read(file.get(), &extra, 1) != 0) return {};
		if (observed) *observed = st;
		return bytes;
	}

	std::string read_regular(std::string const& path, std::size_t limit, struct stat* observed = nullptr)
	{
		return read_regular_at(AT_FDCWD, path, limit, observed);
	}
} // namespace retinue::service
