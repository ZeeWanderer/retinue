module;

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utf8_range.h>
#include <utility>
#include <vector>

export module retinue.warframe.resources;
export import :decoder;
import retinue.launch;

namespace retinue::warframe
{
	namespace fs = std::filesystem;
	namespace
	{
		constexpr std::string_view splits = "HBF";
		constexpr unsigned block_limit = 0x40000;

		template <typename T>
		T little(char const* p)
		{
			T x;
			std::memcpy(&x, p, sizeof(T));
			if constexpr (std::endian::native == std::endian::big) return std::byteswap(x);
			return x;
		}

		std::uint32_t big(unsigned char const* p)
		{
			std::uint32_t x;
			std::memcpy(&x, p, sizeof(x));
			if constexpr (std::endian::native == std::endian::little) return std::byteswap(x);
			return x;
		}

		Status exact(int fd, std::uint64_t at, std::span<char> bytes)
		{
			while (!bytes.empty())
			{
				auto n = ::pread(fd, bytes.data(), bytes.size(), at);
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "short cache read", n < 0 ? errno : 0);
				bytes = bytes.subspan(n);
				at += n;
			}
			return {};
		}
	} // namespace

	export Result<std::string> cache_directory()
	{
		fs::path path;
		if (auto* env = std::getenv("WFINSPECT_CACHE_DIR")) path = env;
		else
		{
			auto app = session::installation(230410);
			if (!app) return std::unexpected(app.error());
			if (!*app) return fail(Errc::io, "Warframe installation not found");
			path = fs::path(**app) / "Cache.Windows";
		}
		std::error_code ec;
		auto resolved = fs::canonical(path, ec);
		if (ec || !fs::is_directory(resolved, ec)) return fail(Errc::io, "Warframe cache unavailable", ec.value());
		return resolved.native();
	}

	export Result<std::set<std::string>> packages(std::string const& directory)
	{
		std::set<std::string> out;
		std::error_code ec;
		for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
		{
			auto filename = it->path().filename().string();
			if (filename.size() > 6 && splits.contains(filename[0]) && filename[1] == '.' && filename.ends_with(".toc"))
				out.emplace(filename.substr(2, filename.size() - 6));
		}
		if (ec) return fail(Errc::io, "list cache directory", ec.value());
		return out;
	}

	export struct Resource
	{
		char split;
		std::string path;
		std::uint64_t offset;
		unsigned compressed;
		unsigned size;
	};

	export struct Selection
	{
		char split{};
		std::string_view exact;
		std::string_view contains;
		std::span<std::string_view const> paths{};

		bool matches(std::string_view parent, std::string_view name) const
		{
			if (!paths.empty())
			{
				return std::ranges::any_of(paths,
					[&](auto path)
					{
						return path.size() == parent.size() + name.size() + 1 && path.starts_with(parent) &&
						       path[parent.size()] == '/' && path.ends_with(name);
					});
			}
			if (!exact.empty())
			{
				auto path = exact;
				if (path.starts_with('/')) path.remove_prefix(1);
				if (parent.size() > 1)
				{
					auto prefix = parent.substr(1);
					if (!path.starts_with(prefix) || path.substr(prefix.size(), 1) != "/") return false;
					path.remove_prefix(prefix.size() + 1);
				}
				return path == name;
			}
			if (contains.empty() || parent.contains(contains) || name.contains(contains)) return true;
			if (!contains.contains('/')) return false;
			return (std::string(parent) + (parent == "/" ? "" : "/") + std::string(name)).contains(contains);
		}
	};

	namespace
	{
		Status table(int fd, char split, Selection select, std::vector<Resource>& result)
		{
			constexpr unsigned header = 8, record = 96;
			struct stat info{};
			if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size < header ||
				(info.st_size - header) % record || info.st_size > (1LL << 30))
				return fail(Errc::decode, "invalid cache table size");
			std::vector<std::string> directories{"/"};
			std::size_t names = 0;
			std::map<std::string, std::size_t, std::less<>> index;
			std::array<char, record * 512> buffer;
			for (auto at = off_t(header); at < info.st_size;)
			{
				auto n = std::min(buffer.size(), std::size_t(info.st_size - at));
				if (auto got = exact(fd, at, std::span(buffer).first(n)); !got) return got;
				at += off_t(n);
				for (std::size_t i = 0; i < n; i += record)
				{
					auto* bytes = buffer.data() + i;
					auto offset = little<std::int64_t>(bytes);
					auto parent = little<std::uint32_t>(bytes + 28);
					if (parent >= directories.size()) return fail(Errc::decode, "invalid cache parent");
					std::string_view name(bytes + 32, ::strnlen(bytes + 32, 64));
					if (name.empty()) continue;
					if (name.find_first_of("/\\") != name.npos || !utf8_range_IsValid(name.data(), name.size()))
						return fail(Errc::decode, "invalid cache name");
					auto& base = directories[parent];
					if (offset != -1 && !select.matches(base, name)) continue;
					if (base.size() + name.size() > 4096) return fail(Errc::invalid, "resource path too long");
					auto path = base;
					if (parent != 0) path += '/';
					path += name;
					names += path.size();
					if (names > (256u << 20)) return fail(Errc::invalid, "excessive cache index");
					if (offset == -1)
					{
						directories.push_back(std::move(path));
						continue;
					}
					auto encoded = little<std::int32_t>(bytes + 16);
					auto size = little<std::int32_t>(bytes + 20);
					if (offset < 0 || encoded < 0 || size < 0) return fail(Errc::decode, "negative resource range");
					// Patches append another record. Preserve the first position,
					// updating the range instead of reading an obsolete copy.
					auto [entry, first] = index.try_emplace(path, result.size());
					Resource resource{split, std::move(path), std::uint64_t(offset), unsigned(encoded), unsigned(size)};
					if (first) result.push_back(std::move(resource));
					else result[entry->second] = std::move(resource);
				}
			}
			return {};
		}
	} // namespace

	export class Package
	{
		std::string directory_, name_;
		std::vector<Resource> entries_;
		std::array<session::Fd, 3> data_;

		Package(std::string directory, std::string name) : directory_(std::move(directory)), name_(std::move(name)) {}
		std::string base(char split) const
		{
			return directory_ + "/" + split + "." + name_;
		}

	public:
		static Result<Package> open(std::string directory, std::string name, Selection select = {})
		{
			if (name.empty() ||
				name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != name.npos)
				return fail(Errc::invalid, "invalid package name");
			Package out(std::move(directory), std::move(name));
			bool found = false;
			for (auto split : splits)
			{
				if (select.split && split != select.split) continue;
				session::Fd toc(::open((out.base(split) + ".toc").c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
				if (toc.get() < 0)
				{
					if (errno == ENOENT) continue;
					return fail(Errc::io, "open cache table", errno);
				}
				found = true;
				auto status = table(toc.get(), split, select, out.entries_);
				if (!status) return std::unexpected(status.error());
			}
			if (!found) return fail(Errc::io, "package not found");
			return out;
		}

		std::span<Resource const> entries() const
		{
			return entries_;
		}

		Result<std::string> read(Resource const& file, Decoder& decoder, std::size_t limit)
		{
			if (std::max(file.compressed, file.size) > limit) return fail(Errc::invalid, "resource exceeds byte limit");
			auto split = splits.find(file.split);
			if (split == splits.npos) return fail(Errc::invalid, "invalid resource split");
			auto& fd = data_[split];
			if (fd.get() < 0)
				fd = session::Fd(::open((base(file.split) + ".cache").c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
			if (fd.get() < 0) return fail(Errc::io, "open cache data", errno);
			struct stat s{};
			if (::fstat(fd.get(), &s) || !S_ISREG(s.st_mode) || file.offset > std::uint64_t(s.st_size) ||
				file.compressed > std::uint64_t(s.st_size) - file.offset)
				return fail(Errc::decode, "resource outside data file");
			if (file.compressed == file.size)
			{
				std::string output;
				Status read;
				output.resize_and_overwrite(file.size,
					[&](char* data, std::size_t)
					{
						read = exact(fd.get(), file.offset, {data, file.size});
						return read ? file.size : 0u;
					});
				if (!read) return std::unexpected(read.error());
				return output;
			}

			std::string output, input;
			unsigned at = 0;
			while (at < file.compressed)
			{
				auto left = file.compressed - at;
				unsigned encoded = left, expanded = file.size;
				unsigned char header[8]{};
				if (left >= sizeof(header))
				{
					auto status = exact(fd.get(), file.offset + at, {reinterpret_cast<char*>(header), 8});
					if (!status) return std::unexpected(status.error());
				}
				if (header[0] == 0x80 && (header[7] & 0x0f) == 1)
				{
					encoded = (big(header) >> 2) & 0xffffff;
					expanded = (big(header + 4) >> 5) & 0xffffff;
					at += 8;
				}
				else if (at != 0) return fail(Errc::decode, "missing cache block header");
				if (!encoded || !expanded || encoded > block_limit || encoded > file.compressed - at ||
					expanded > file.size - output.size())
					return fail(Errc::decode, "invalid compressed block lengths");
				input.resize(encoded);
				if (auto status = exact(fd.get(), file.offset + at, input); !status)
					return std::unexpected(status.error());
				auto old = output.size();
				Status decoded;
				output.resize_and_overwrite(old + expanded,
					[&](char* data, std::size_t)
					{
						decoded = decoder.decode(input, {data + old, expanded});
						return decoded ? old + expanded : old;
					});
				if (!decoded) return std::unexpected(decoded.error());
				at += encoded;
			}
			if (output.size() != file.size) return fail(Errc::decode, "incorrect expanded resource size");
			return output;
		}
	};
} // namespace retinue::warframe
