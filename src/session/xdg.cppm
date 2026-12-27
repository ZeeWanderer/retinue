module;
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

export module retinue.xdg;
import retinue.files;
import retinue.loop;
import retinue.result;

export namespace retinue::xdg
{
	namespace fs = std::filesystem;

	Result<std::string> executable(fs::path const& path)
	{
		if (!path.is_absolute()) return fail(Errc::invalid, "absolute launcher path required");
		// GIO checks argv[0] before expanding %% field codes. Keep a path
		// containing '%' in the arguments in that case, without using a shell.
		std::string value = path.native().contains('%') ? "/usr/bin/env -- \"" : "\"";
		// Desktop string escapes are decoded before Exec quotes and field codes.
		for (unsigned char c : path.native())
		{
			if (c < 32 || c == 127 || c == '=') return fail(Errc::invalid, "unsupported character in launcher path");
			if (c == '\\') value += "\\\\\\\\";
			else
			{
				if (c == '"' || c == '`' || c == '$') value += "\\\\";
				if (c == '%') value += '%';
				value += char(c);
			}
		}
		value += '"';
		return value;
	}

	Result<std::optional<std::string>> existing(fs::path const& path)
	{
		session::Fd in(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
		if (in.get() < 0)
		{
			if (errno == ENOENT) return {};
			return fail(Errc::io, "open desktop file", errno);
		}
		struct stat st{};
		if (::fstat(in.get(), &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid())
			return fail(Errc::invalid, "expected a user-owned desktop file");
		auto data = files::read(in.get(), 4u << 20);
		if (!data) return std::unexpected(data.error());
		return std::optional<std::string>(std::move(*data));
	}

	Status install(fs::path const& path, std::string_view bytes)
	{
		auto prior = existing(path);
		if (!prior) return std::unexpected(prior.error());
		if (*prior && **prior == bytes) return {};
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		if (ec) return fail(Errc::io, "create desktop directory", ec.value());
		auto temp = path.string() + ".XXXXXX";
		session::Fd out(::mkostemp(temp.data(), O_CLOEXEC));
		if (out.get() < 0) return fail(Errc::io, "prepare desktop file", errno);
		while (!bytes.empty())
		{
			auto n = ::write(out.get(), bytes.data(), bytes.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) break;
			bytes.remove_prefix(std::size_t(n));
		}
		if (!bytes.empty() || ::rename(temp.c_str(), path.c_str()))
		{
			auto code = errno;
			::unlink(temp.c_str());
			return fail(Errc::io, "install desktop file", code);
		}
		return {};
	}
} // namespace retinue::xdg
