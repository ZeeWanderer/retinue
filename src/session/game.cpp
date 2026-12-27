module;

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fcntl.h>
#include <format>
#include <linux/magic.h>
#include <map>
#include <memory>
#include <optional>
#include <openssl/evp.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <utility>

module retinue.game;

namespace retinue::session
{
	namespace
	{
		namespace fs = std::filesystem;

		std::string_view take(std::string_view& line, char stop)
		{
			auto end = line.find(stop);
			auto word = line.substr(0, end);
			line.remove_prefix(end == line.npos ? line.size() : end + 1);
			return word;
		}

		bool number(std::string_view text, auto& value, int base = 10)
		{
			if (text.empty()) return false;
			auto end = text.data() + text.size();
			auto [at, ec] = std::from_chars(text.data(), end, value, base);
			return ec == std::errc{} && at == end;
		}

		std::string proc(pid_t pid, char const* file)
		{
			return "/proc/" + std::to_string(pid) + "/" + file;
		}

		bool valid(ProcessId process)
		{
			auto now = identify(process.pid);
			return now && *now == process;
		}

		Result<Role> classify(GamePolicy policy, pid_t pid)
		{
			Fd fd(::open(proc(pid, "cmdline").c_str(), O_RDONLY | O_CLOEXEC));
			if (fd.get() < 0) return fail(Errc::io, "read game command", errno);
			struct stat s{};
			if (::fstat(fd.get(), &s) || s.st_uid != ::geteuid()) return Role::unrelated;
			std::array<char, 8192> buffer;
			auto n = ::read(fd.get(), buffer.data(), buffer.size());
			if (n < 0) return fail(Errc::io, "read game command", errno);
			std::string_view arguments(buffer.data(), n);
			auto command = take(arguments, '\0');
			auto filename = command.substr(command.find_last_of("/\\") + 1);
			if (filename == "wine64-preloader" || filename == "wine-preloader") command = take(arguments, '\0');
			return policy.classify(command, arguments);
		}

		Proton compat(ProcessId process)
		{
			std::unique_ptr<FILE, decltype(&std::fclose)> input(
				std::fopen(proc(process.pid, "environ").c_str(), "re"), std::fclose);
			if (!input) return {};
			Proton result;
			std::string key;
			for (int i = 0; i < 2 * 1024 * 1024; ++i)
			{
				int ch = std::getc(input.get());
				if (ch == EOF) break;
				if (ch)
				{
					if (key.size() <= 8192) key.push_back(char(ch));
					continue;
				}
				if (key.size() <= 8192 && key.contains('='))
				{
					auto name = key.substr(0, key.find('='));
					auto value = key.substr(name.size() + 1);
					if (name == "STEAM_COMPAT_DATA_PATH" && value.starts_with('/')) result.compat_data = value;
					else if (name == "WINEPREFIX" && value.starts_with('/')) result.wine_prefix = value;
					else if (name == "LD_LIBRARY_PATH" || name == "PATH" || name == "WINEDLLPATH" ||
							 name == "WINEESYNC" || name == "WINEFSYNC" || name == "WINELOADER" ||
							 name == "WINENTSYNC" || name == "WINESERVER" || name == "STEAM_COMPAT_TOOL_PATHS")
						result.runtime.emplace(std::move(name), std::move(value));
				}
				key.clear();
			}
			if (!valid(process)) return {};
			if (!result.compat_data) result.compat_data = result.wine_prefix;
			if (!result.compat_data) return {};
			fs::path path(*result.compat_data);
			if (path.filename().empty()) path = path.parent_path();
			if (path.filename() == "pfx") path = path.parent_path();
			result.compat_data = path.native();
			if (!result.wine_prefix) result.wine_prefix = (path / "pfx").native();
			return result;
		}

		bool matches_device(int fd, dev_t device, dev_t mapping)
		{
			if (device == mapping) return true;
			// maps reports the superblock device. On Btrfs, stat reports the
			// subvolume device instead. Resolve the open file's actual mount.
			struct statfs fsinfo{};
			struct statx info{};
			if (::fstatfs(fd, &fsinfo) || fsinfo.f_type != BTRFS_SUPER_MAGIC ||
				::statx(fd, "", AT_EMPTY_PATH, STATX_MNT_ID, &info) || !(info.stx_mask & STATX_MNT_ID))
				return false;
			std::unique_ptr<FILE, decltype(&std::fclose)> mounts(std::fopen("/proc/self/mountinfo", "re"), std::fclose);
			if (!mounts) return false;
			unsigned long long id{};
			unsigned major_id{}, minor_id{};
			while (std::fscanf(mounts.get(), "%llu %*u %u:%u%*[^\n]", &id, &major_id, &minor_id) == 3)
			{
				if (id == info.stx_mnt_id) return makedev(major_id, minor_id) == mapping;
			}
			return false;
		}

		bool unchanged(fs::path const& path, struct stat const& a)
		{
			struct stat b{};
			return !::stat(path.c_str(), &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino &&
			       a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
			       a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_sec == b.st_ctim.tv_sec &&
			       a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
		}

		Result<FileIdentity> hash_file(fs::path const& path, Loaded const* expected, Executable* image = nullptr)
		{
			Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
			if (file.get() < 0) return fail(Errc::io, "open file for identification", errno);
			struct stat a{};
			if (::fstat(file.get(), &a) || !S_ISREG(a.st_mode)) return fail(Errc::io, "expected regular game file");
			if (expected && (a.st_ino != expected->inode || !matches_device(file.get(), a.st_dev, expected->device) ||
								!valid(expected->process)))
				return fail(Errc::invalid, "loaded game image no longer matches installation");
			std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> digest(EVP_MD_CTX_new(), EVP_MD_CTX_free);
			if (!digest) return fail(Errc::allocation, "allocate file digest");
			if (!EVP_DigestInit_ex(digest.get(), EVP_sha256(), nullptr))
				return fail(Errc::io, "initialize file digest");
			if (image)
			{
				if (a.st_size <= 0 || a.st_size > (256 << 20)) return fail(Errc::invalid, "invalid executable size");
				image->snapshot = a;
				image->bytes.reserve(a.st_size);
			}
			std::array<char, 65536> buffer;
			for (;;)
			{
				auto n = ::read(file.get(), buffer.data(), buffer.size());
				if (n < 0 && errno == EINTR) continue;
				if (n < 0) return fail(Errc::io, "read game file", errno);
				if (!n) break;
				if (image)
				{
					if (std::size_t(n) > std::size_t(a.st_size) - image->bytes.size())
						return fail(Errc::invalid, "executable changed while reading");
					image->bytes.append(buffer.data(), n);
				}
				if (!EVP_DigestUpdate(digest.get(), buffer.data(), n)) return fail(Errc::io, "update file digest");
			}
			std::array<unsigned char, 32> hash;
			unsigned length{};
			if (!EVP_DigestFinal_ex(digest.get(), hash.data(), &length) || length != hash.size())
				return fail(Errc::io, "finalize file digest");
			if (!unchanged(path, a) || (image && image->bytes.size() != std::size_t(a.st_size)) ||
				(expected && !valid(expected->process)))
				return fail(Errc::invalid, "game file changed during identification");
			FileIdentity result{{}, std::uint64_t(a.st_size), {}};
			result.sha256.reserve(64);
			for (auto byte : hash) result.sha256 += std::format("{:02x}", byte);
			if (a.st_mtim.tv_sec >= 0)
				result.modified_ms = std::uint64_t(a.st_mtim.tv_sec) * 1000 + a.st_mtim.tv_nsec / 1000000;
			return result;
		}

		std::optional<Loaded> match_image(ProcessId process, std::string_view line, auto const& accept)
		{
			auto range = take(line, ' ');
			auto mode = take(line, ' ');
			auto offset = take(line, ' ');
			auto dev = take(line, ' ');
			auto ino = take(line, ' ');
			auto start = line.find_first_not_of(' ');
			if (mode.empty() || mode.front() != 'r' || start == line.npos || line[start] != '/') return {};
			line.remove_prefix(start);
			std::uint64_t address{}, position{};
			unsigned major_id{}, minor_id{};
			ino_t inode{};
			if (!number(take(range, '-'), address, 16) || !number(offset, position, 16) || position != 0 ||
				!number(take(dev, ':'), major_id, 16) || !number(dev, minor_id, 16) || !number(ino, inode) || !inode)
				return {};
			std::string path;
			while (!line.empty())
			{
				if (line.size() >= 4 && line[0] == '\\' && line[1] >= '0' && line[1] <= '3' && line[2] >= '0' &&
					line[2] <= '7' && line[3] >= '0' && line[3] <= '7')
				{
					path.push_back(char((line[1] - '0') * 64 + (line[2] - '0') * 8 + line[3] - '0'));
					line.remove_prefix(4);
				}
				else
				{
					path.push_back(line.front());
					line.remove_prefix(1);
				}
			}
			if (path.contains('\0') || !accept(path)) return {};
			return Loaded{process, std::move(path), address, makedev(major_id, minor_id), inode};
		}

		template <class Accept>
		Result<Loaded> loaded(ProcessId process, Accept accept);
	} // namespace

	Result<Running> discover(GamePolicy policy, std::optional<pid_t> pid)
	{
		Running state;
		std::optional<Error> rejected;
		auto consider = [&](pid_t candidate) -> Status
		{
			auto role = classify(policy, candidate);
			if (!role || *role == Role::unrelated)
			{
				if (!pid) return {};
				if (!role) return std::unexpected(role.error());
				return fail(Errc::invalid, "process does not belong to this game");
			}
			auto id = identify(candidate);
			if (!id)
			{
				if (!pid && id.error().detail == ENOENT) return {};
				return std::unexpected(id.error());
			}
			// Verify the role against the start time before accepting an argv match.
			auto current = classify(policy, candidate);
			if (!current || *current != *role || !valid(*id))
			{
				if (pid) return fail(Errc::invalid, "game process changed");
				return {};
			}
			if (*role == Role::launcher)
			{
				state.launcher = *id;
				return {};
			}
			auto image = loaded(*id, policy.accept_image);
			if (!image) rejected = image.error();
			else if (state.game) return fail(Errc::invalid, "multiple game processes; select --pid");
			else state.game = std::move(*image);
			return {};
		};
		if (pid)
		{
			if (*pid <= 0) return fail(Errc::invalid, "invalid game PID");
			if (auto status = consider(*pid); !status) return std::unexpected(status.error());
		}
		else
		{
			std::error_code ec;
			for (fs::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec))
			{
				pid_t value{};
				if (!number(it->path().filename().native(), value)) continue;
				if (auto status = consider(value); !status) return std::unexpected(status.error());
			}
			if (ec) return fail(Errc::io, "enumerate game sessions", ec.value());
		}
		if (!state.game && rejected) return std::unexpected(*rejected);
		if (policy.uses_proton_prefix)
		{
			if (state.game) state.proton = compat(state.game->process);
			else if (state.launcher) state.proton = compat(*state.launcher);
		}
		return state;
	}

	namespace
	{
		template <class Accept>
		Result<Loaded> loaded(ProcessId process, Accept accept)
		{
			std::unique_ptr<FILE, decltype(&std::fclose)> maps(
				std::fopen(proc(process.pid, "maps").c_str(), "re"), std::fclose);
			if (!maps) return fail(Errc::io, "read loaded game images", errno);
			std::optional<Loaded> image;
			char buffer[16384];
			while (std::fgets(buffer, sizeof(buffer), maps.get()))
			{
				std::string_view line(buffer);
				if (!line.ends_with('\n')) return fail(Errc::decode, "truncated game mapping");
				line.remove_suffix(1);
				auto match = match_image(process, line, accept);
				if (!match) continue;
				if (image &&
					(image->inode != match->inode || image->device != match->device || image->path != match->path))
					return fail(Errc::invalid, "ambiguous game image");
				if (!image) image = std::move(match);
			}
			if (std::ferror(maps.get()) || !valid(process)) return fail(Errc::io, "game changed during discovery");
			if (!image) return fail(Errc::invalid, "game image not loaded");
			return std::move(*image);
		}
	} // namespace

	Result<Loaded> process_image(pid_t pid)
	{
		if (pid <= 0) return fail(Errc::invalid, "expected a positive PID");
		auto process = identify(pid);
		if (!process) return std::unexpected(process.error());
		struct stat st{};
		if (::stat(proc(pid, "stat").c_str(), &st) || st.st_uid != ::geteuid())
			return fail(Errc::invalid, "expected a process owned by the current user");
		std::error_code ec;
		auto path = fs::read_symlink(proc(pid, "exe"), ec);
		if (ec || path.empty()) return fail(Errc::io, "resolve process executable", ec.value());
		return loaded(*process, [&](std::string_view p) { return p == path.native(); });
	}

	Result<FileIdentity> fingerprint(fs::path const& path)
	{
		return hash_file(path, nullptr);
	}
	Result<FileIdentity> fingerprint(Loaded const& image)
	{
		return hash_file(image.path, &image);
	}

	bool Executable::unchanged(fs::path const& path) const
	{
		return session::unchanged(path, snapshot);
	}

	static Result<Executable> capture(fs::path const& path, Loaded const* expected)
	{
		Executable image;
		auto identity = hash_file(path, expected, &image);
		if (!identity) return std::unexpected(identity.error());
		image.identity = std::move(*identity);
		return image;
	}

	Result<Executable> read_executable(fs::path const& path)
	{
		return capture(path, nullptr);
	}
	Result<Executable> read_executable(Loaded const& image)
	{
		return capture(image.path, &image);
	}
} // namespace retinue::session
