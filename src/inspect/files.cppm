module;

#include <array>
#include <cerrno>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>
#include <yyjson.h>

export module retinue.inspect.files;
import retinue.loop;
import retinue.files;

export namespace retinue::inspect::files
{
	using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
	using JsonText = std::unique_ptr<char, decltype(&std::free)>;

	Json json(std::string_view bytes)
	{
		return Json(yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
	}

	JsonText write(yyjson_val* node)
	{
		return JsonText(yyjson_val_write(node, 0, nullptr), std::free);
	}

	std::string_view string(yyjson_val* value)
	{
		if (!yyjson_is_str(value)) return {};
		return {yyjson_get_str(value), yyjson_get_len(value)};
	}

	using retinue::files::read;

	Status output(std::string_view bytes, int fd = STDOUT_FILENO)
	{
		while (!bytes.empty())
		{
			auto n = ::write(fd, bytes.data(), bytes.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "write diagnostic output", errno);
			bytes.remove_prefix(n);
		}
		return {};
	}
} // namespace retinue::inspect::files
