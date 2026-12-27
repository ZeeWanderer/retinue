module;
#include <cerrno>
#include <cstdio>
#include <expected>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

export module retinue.daemon.storage.credential;
import retinue.loop;

export namespace retinue::service
{
	// The generation holds the exclusive directory lock. Only a blocking job
	// touches the file. A missing credential and an unreadable one are distinct.
	class Credential
	{
		std::string root_, name_;

		session::Fd directory() const
		{
			session::Fd dir(::open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
			struct stat st{};
			if (dir.get() < 0 || ::fstat(dir.get(), &st) || st.st_uid != ::geteuid() || (st.st_mode & 0077))
				return session::Fd();
			return dir;
		}

	public:
		Credential(std::string const& root, std::string const& name) : root_(root), name_(name) {}
		Result<std::string> load() const
		{
			auto dir = directory();
			if (dir.get() < 0) return fail(Errc::io, "session directory");
			session::Fd file(::openat(dir.get(), name_.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
			if (file.get() < 0 && errno == ENOENT) return std::string{};
			struct stat st{};
			if (file.get() < 0 || ::fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() ||
				st.st_nlink != 1 || (st.st_mode & 0077) || st.st_size < 1 || st.st_size > 16384)
				return fail(Errc::io, "session file");
			std::string bytes(st.st_size, '\0');
			for (std::size_t pos = 0; pos < bytes.size();)
			{
				auto got = ::read(file.get(), bytes.data() + pos, bytes.size() - pos);
				if (got < 0 && errno == EINTR) continue;
				if (got <= 0) return fail(Errc::io, "session read");
				pos += std::size_t(got);
			}
			return bytes;
		}

		Status replace(std::string_view bytes) const
		{
			auto dir = directory();
			if (dir.get() < 0) return fail(Errc::io, "session directory");
			auto temp = name_ + ".new";
			if (::unlinkat(dir.get(), temp.c_str(), 0) && errno != ENOENT) return fail(Errc::io, "session staging");
			if (bytes.empty())
			{
				if (::unlinkat(dir.get(), name_.c_str(), 0) && errno != ENOENT)
					return fail(Errc::io, "session removal");
			}
			else
			{
				if (bytes.size() > 16384) return fail(Errc::invalid, "session size");
				session::Fd file(
					::openat(dir.get(), temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
				if (file.get() < 0) return fail(Errc::io, "session creation");
				while (!bytes.empty())
				{
					auto n = ::write(file.get(), bytes.data(), bytes.size());
					if (n < 0 && errno == EINTR) continue;
					if (n <= 0) break;
					bytes.remove_prefix(std::size_t(n));
				}
				if (!bytes.empty() || ::fsync(file.get()) ||
					::renameat(dir.get(), temp.c_str(), dir.get(), name_.c_str()))
				{
					::unlinkat(dir.get(), temp.c_str(), 0);
					return fail(Errc::io, "session publication");
				}
			}
			if (::fsync(dir.get())) return fail(Errc::io, "session sync");
			return {};
		}
	};
} // namespace retinue::service
