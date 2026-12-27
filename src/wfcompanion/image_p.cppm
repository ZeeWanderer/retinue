module;
#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

export module retinue.wf.image_p;
import retinue.loop;
import retinue.media;

export namespace retinue::wf
{
	Result<paint::Image> saved_image(char const* path)
	{
		session::Fd file(::open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
		struct stat st{};
		if (file.get() < 0 || ::fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			st.st_size > (128 << 20))
			return fail(Errc::invalid, "invalid saved relic image");
		std::vector<std::byte> data(st.st_size);
		for (std::size_t offset = 0; offset < data.size();)
		{
			auto n = ::read(file.get(), data.data() + offset, data.size() - offset);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "read saved relic image", n < 0 ? errno : 0);
			offset += n;
		}
		return paint::Image::decode(data, 32u << 20, 16384);
	}

} // namespace retinue::wf
