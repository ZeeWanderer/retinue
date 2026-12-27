module;

#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
#include <picosha2.h>

module retinue.pictures:thumbnails_p;
import retinue.files;
import retinue.loop;
import retinue.protocol.common;
import retinue.raster;

namespace retinue::session::thumbnails
{
	constexpr unsigned max_edge = 2048;
	constexpr std::string_view recipe = "retinue-lanczos-v1-";
	constexpr std::string_view suffix = ".thumb";
	constexpr char generation[] = ".retinue-thumbnails-v1";
	constexpr auto read_flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_NOCTTY;

	bool valid_digest(std::string_view value)
	{
		return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
	}

	bool recognized(std::string_view name)
	{
		if (!name.starts_with(recipe) || !name.ends_with(suffix)) return false;
		name.remove_prefix(recipe.size());
		name.remove_suffix(suffix.size());
		if (name.size() < 66 || !valid_digest(name.substr(0, 64)) || name[64] != '-' || name[65] == '0') return false;
		unsigned edge{};
		auto end = name.data() + name.size();
		auto [last, ec] = std::from_chars(name.data() + 65, end, edge);
		return ec == std::errc{} && last == end && edge > 0 && edge <= max_edge;
	}

	Result<Fd> folder(std::string const& directory, bool create)
	{
		namespace fs = std::filesystem;
		fs::path path(directory);
		if (!path.is_absolute() || !path.has_filename() || directory.contains('\0') || path.filename() == "." ||
			path.filename() == "..")
			return fail(Errc::invalid, "thumbnail directory");
		Fd fd(::open(path.c_str(), O_DIRECTORY | read_flags));
		if (fd.get() < 0 && errno == ENOENT && create)
		{
			std::error_code ec;
			fs::create_directories(path.parent_path(), ec);
			if (ec) return fail(Errc::io, "create thumbnail parent", ec.value());
			if (::mkdir(path.c_str(), 0700) && errno != EEXIST)
				return fail(Errc::io, "create thumbnail directory", errno);
			fd = Fd(::open(path.c_str(), O_DIRECTORY | read_flags));
		}
		if (fd.get() < 0) return fail(Errc::io, "open thumbnail directory", errno);
		struct stat info{};
		if (::fstat(fd.get(), &info) || info.st_uid != ::geteuid() || (info.st_mode & 0022))
			return fail(Errc::invalid, "expected private thumbnail directory");
		return fd;
	}

	bool regular(struct stat const& info)
	{
		return S_ISREG(info.st_mode) && info.st_nlink == 1 && info.st_uid == ::geteuid();
	}

	struct Lookup
	{
		Fd directory{}, ticket{};
		std::string name, data;

		// Pin this generation across CPU work without holding a lock across
		// graph nodes. Clear unlinks the ticket under the publication lock.
		void publish(std::string_view bytes) const
		{
			if (bytes.empty() || ::flock(directory.get(), LOCK_EX)) return;
			struct stat info{};
			if (::fstat(ticket.get(), &info) || !regular(info)) return;
			if (::fstatat(directory.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0)
			{
				if (!regular(info)) return;
			}
			else if (errno != ENOENT) return;
			// Keep the atomic temporary and rename relative to the inspected directory.
			(void)files::publish("/proc/self/fd/" + std::to_string(directory.get()) + "/" + name, bytes);
		}
	};

	std::size_t limit(unsigned edge)
	{
		return 4096 + std::size_t(edge) * edge * 8;
	}

	Lookup lookup(std::string const& directory, std::string const& source, unsigned edge)
	{
		auto root = folder(directory, true);
		if (!root) return {};
		Fd ticket(::openat(root->get(), generation, read_flags | O_CREAT, 0600));
		struct stat info{};
		if (ticket.get() < 0 || ::fstat(ticket.get(), &info) || !regular(info) || info.st_size) return {};
		auto name = std::string(recipe) + source + "-" + std::to_string(edge) + std::string(suffix);
		Lookup entry{std::move(*root), std::move(ticket), std::move(name), {}};
		Fd file(::openat(entry.directory.get(), entry.name.c_str(), read_flags));
		if (file.get() < 0 || ::fstat(file.get(), &info) || !regular(info) || info.st_size <= 64 ||
			info.st_size > off_t(limit(edge)))
			return entry;
		auto data = files::read(file.get(), limit(edge));
		if (data && data->size() == std::size_t(info.st_size)) entry.data = std::move(*data);
		return entry;
	}

	// Bind the PNG to the entire recipe, not just its own bytes: a perfectly
	// valid thumbnail copied from another digest or size is still a miss.
	std::string checksum(std::string_view name, std::string_view png)
	{
		picosha2::hash256_one_by_one hash;
		hash.process(name.begin(), name.end());
		while (!png.empty())
		{
			auto chunk = png.substr(0, 65536);
			hash.process(chunk.begin(), chunk.end());
			png.remove_prefix(chunk.size());
		}
		hash.finish();
		return picosha2::get_hash_hex_string(hash);
	}

	std::optional<paint::Image> decode(Lookup const& entry, unsigned edge, std::size_t pixels)
	{
		if (entry.data.size() <= 64) return {};
		std::string_view png(entry.data);
		png.remove_prefix(64);
		if (!png.starts_with("\x89PNG\r\n\x1a\n") || !entry.data.starts_with(checksum(entry.name, png))) return {};
		auto image = paint::Image::decode(std::as_bytes(std::span(png)), pixels, int(edge));
		if (!image) return {};
		return std::move(*image);
	}

	std::string encode(Lookup const& entry, paint::Image const& image, unsigned edge)
	{
		if (entry.ticket.get() < 0) return {};
		auto png = paint::png(image);
		if (!png || png->size() > limit(edge) - 64) return {};
		std::string_view bytes(reinterpret_cast<char const*>(png->data()), png->size());
		auto data = checksum(entry.name, bytes);
		data.append(bytes);
		return data;
	}

	struct CloseDir
	{
		void operator()(DIR* dir) const
		{
			::closedir(dir);
		}
	};

	Result<service::ArtworkUsage> storage(std::string const& directory, bool clear, std::stop_token stop)
	{
		service::ArtworkUsage usage{};
		usage.directory = directory;
		if (clear) usage.cleared_bytes = 0;
		if (stop.stop_requested()) return fail(Errc::cancelled, "thumbnail inspection stopped");
		if (directory.empty()) return usage;
		auto root = folder(directory, false);
		if (!root)
		{
			if (root.error().code == Errc::io && root.error().detail == ENOENT) return usage;
			return std::unexpected(root.error());
		}
		auto fd = root->get();
		if (::flock(fd, clear ? LOCK_EX : LOCK_SH)) return fail(Errc::io, "lock thumbnail directory", errno);
		auto listing = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
		if (listing < 0) return fail(Errc::io, "open thumbnail listing", errno);
		std::unique_ptr<DIR, CloseDir> stream(::fdopendir(listing));
		if (!stream)
		{
			auto error = errno;
			::close(listing);
			return fail(Errc::io, "open thumbnail listing", error);
		}
		for (;;)
		{
			if (stop.stop_requested()) return fail(Errc::cancelled, "thumbnail inspection stopped");
			errno = 0;
			auto* entry = ::readdir(stream.get());
			if (!entry)
			{
				if (errno) return fail(Errc::io, "list thumbnails", errno);
				return usage;
			}
			std::string_view name = entry->d_name;
			bool marker = name == generation;
			if (marker ? !clear : !recognized(name)) continue;
			struct stat info{};
			if (::fstatat(fd, entry->d_name, &info, AT_SYMLINK_NOFOLLOW))
			{
				if (errno == ENOENT) continue;
				return fail(Errc::io, "inspect thumbnail", errno);
			}
			if (!regular(info) || (marker && info.st_size)) continue;
			if (clear)
			{
				if (::unlinkat(fd, entry->d_name, 0))
				{
					if (errno == ENOENT) continue;
					return fail(Errc::io, "remove thumbnail", errno);
				}
				*usage.cleared_bytes += info.st_size;
			}
			else
			{
				++usage.files;
				++usage.images;
				usage.bytes += info.st_size;
			}
		}
	}
} // namespace retinue::session::thumbnails
