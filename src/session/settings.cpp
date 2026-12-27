module;

#include <cerrno>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

module retinue.settings;
import retinue.files;
import retinue.loop;

namespace retinue::session
{
	namespace
	{
		namespace fs = std::filesystem;

		Result<std::optional<std::string>> read(int directory, fs::path const& path, std::size_t limit)
		{
			Fd file(::openat(directory, path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
			if (file.get() < 0)
			{
				if (errno == ENOENT) return {};
				return fail(Errc::io, "open player document", errno);
			}
			struct stat info{};
			if (::fstat(file.get(), &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid())
				return fail(Errc::invalid, "expected owned player document");
			auto bytes = files::read(file.get(), limit);
			if (!bytes) return std::unexpected(bytes.error());
			return std::move(*bytes);
		}
	} // namespace

	Result<SettingsFile> SettingsFile::open(fs::path path, std::size_t limit)
	{
		if (!path.is_absolute() || !path.has_filename() || !limit)
			return fail(Errc::invalid, "invalid player document path");
		SettingsFile out;
		auto bytes = read(AT_FDCWD, path, limit);
		if (!bytes) return std::unexpected(bytes.error());
		out.contents_ = std::move(*bytes);
		out.limit_ = limit;
		out.path_ = std::move(path);
		return out;
	}

	Status SettingsFile::replace(std::string bytes, bool preserve_mode)
	{
		if (bytes.empty() || bytes.size() > limit_) return fail(Errc::invalid, "player document size");
		return commit(std::move(bytes), preserve_mode);
	}

	Status SettingsFile::erase()
	{
		return commit({}, false);
	}

	Status SettingsFile::commit(std::optional<std::string> next, bool preserve_mode)
	{
		auto parent = path_.parent_path();
		std::error_code ec;
		fs::create_directories(parent, ec);
		if (ec) return fail(Errc::io, "create settings directory", ec.value());
		Fd folder(::open(parent.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
		struct stat info{};
		if (folder.get() < 0 || ::fstat(folder.get(), &info) || info.st_uid != ::geteuid() || (info.st_mode & 0022))
			return fail(Errc::invalid, "expected owned settings directory");
		if (::flock(folder.get(), LOCK_EX | LOCK_NB)) return fail(Errc::io, "another edit is active", errno);
		auto name = path_.filename();
		auto current = read(folder.get(), name, limit_);
		if (!current) return std::unexpected(current.error());
		if (*current != contents_) return fail(Errc::invalid, "document changed on disk; reopen before saving");
		if (contents_ == next) return {};
		if (!next)
		{
			if (::unlinkat(folder.get(), name.c_str(), 0)) return fail(Errc::io, "remove player document", errno);
			contents_.reset();
			if (::fsync(folder.get())) return fail(Errc::io, "sync settings directory", errno);
			return {};
		}
		auto& bytes = *next;
		std::string temporary = "." + name.string() + "." + std::to_string(::getpid());
		Fd file(::openat(folder.get(), temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
		if (file.get() < 0) return fail(Errc::io, "create player document", errno);
		auto abandon = [&](int error) -> Status
		{
			::unlinkat(folder.get(), temporary.c_str(), 0);
			return fail(Errc::io, "write player document", error);
		};
		for (std::size_t offset = 0; offset < bytes.size();)
		{
			auto n = ::write(file.get(), bytes.data() + offset, bytes.size() - offset);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return abandon(errno);
			offset += n;
		}
		if (preserve_mode && contents_ &&
			(::fstatat(folder.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) ||
				::fchmod(file.get(), info.st_mode & 0777)))
			return abandon(errno);
		if (::fsync(file.get()) || ::renameat(folder.get(), temporary.c_str(), folder.get(), name.c_str()))
			return abandon(errno);
		contents_ = std::move(bytes);
		if (::fsync(folder.get())) return fail(Errc::io, "sync settings directory", errno);
		return {};
	}
} // namespace retinue::session
