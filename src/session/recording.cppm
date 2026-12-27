module;

#include <cerrno>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

export module retinue.recording;
export import retinue.observation;

export namespace retinue::session
{

	class Recording
	{
		Fd dir_;
		std::size_t written_{};

		explicit Recording(Fd dir) : dir_(std::move(dir)) {}

	public:
		static Result<Recording> create(std::filesystem::path const& path)
		{
			if (::mkdir(path.c_str(), 0700)) return fail(Errc::io, "capture requires a new directory", errno);
			Fd dir(::open(path.c_str(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC));
			if (dir.get() < 0) return fail(Errc::io, "open capture directory", errno);
			return Recording(std::move(dir));
		}

		Status write(char const* name, std::string_view bytes)
		{
			if (std::string_view(name).contains('/')) return fail(Errc::invalid, "invalid capture filename");
			Fd file(::openat(dir_.get(), name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
			if (file.get() < 0) return fail(Errc::io, "create capture file", errno);
			while (!bytes.empty())
			{
				auto n = ::write(file.get(), bytes.data(), bytes.size());
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "write capture file", n < 0 ? errno : 0);
				written_ += n;
				bytes.remove_prefix(n);
			}
			return {};
		}

		Status bundle(Observation const& source, char const* binary, char const* index, std::string_view json,
			char const* name = nullptr, std::string_view manifest = {})
		{
			if (!source.current()) return fail(Errc::invalid, "process changed before capture publication");
			if (json.size() > (16u << 20)) return fail(Errc::invalid, "capture metadata exceeds limit");
			if (auto ok = write(binary, source.recorded().data); !ok) return ok;
			if (auto ok = write("maps.txt", source.maps()); !ok) return ok;
			if (name)
			{
				if (auto ok = write(name, manifest); !ok) return ok;
			}
			return write(index, json);
		}

		std::size_t written() const
		{
			return written_;
		}
	};
} // namespace retinue::session
