module;
#include <array>
#include <blake3.h>
#include <cerrno>
#include <expected>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

export module retinue.executable;
import retinue.result;

export namespace retinue::executable
{
	struct Stamp
	{
		dev_t device;
		ino_t inode;
		off_t size;
		time_t seconds;
		long nanos;

		static std::optional<Stamp> of(struct stat const& s)
		{
			if (!S_ISREG(s.st_mode) || !(s.st_mode & 0111) || !s.st_size) return {};
			return Stamp{s.st_dev, s.st_ino, s.st_size, s.st_mtim.tv_sec, s.st_mtim.tv_nsec};
		}
		static std::optional<Stamp> at(char const* path)
		{
			struct stat s{};
			return ::stat(path, &s) ? std::nullopt : of(s);
		}
		bool operator==(Stamp const&) const = default;
	};

	using Digest = std::array<unsigned char, BLAKE3_OUT_LEN>;
	Result<Digest> digest(int fd, Stamp expected)
	{
		struct stat s{};
		if (::fstat(fd, &s) || Stamp::of(s) != expected) return fail(Errc::invalid, "candidate changed");
		blake3_hasher hash;
		blake3_hasher_init(&hash);
		char buffer[65536];
		for (off_t at = 0; at < s.st_size;)
		{
			auto n = ::pread(fd, buffer, sizeof(buffer), at);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "read candidate", errno);
			blake3_hasher_update(&hash, buffer, n);
			at += n;
		}
		Digest bytes{};
		blake3_hasher_finalize(&hash, bytes.data(), bytes.size());
		return bytes;
	}
} // namespace retinue::executable
