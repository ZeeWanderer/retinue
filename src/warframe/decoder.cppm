module;

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <lzf.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

export module retinue.warframe.resources:decoder;
import retinue.launch;
import retinue.tool;

namespace retinue::warframe
{
	namespace
	{
		using session::Fd;
		using Callback = unsigned (*)(
			void*, const void*, std::ptrdiff_t, const void*, std::ptrdiff_t, std::ptrdiff_t, std::ptrdiff_t);
		using Decompress = std::ptrdiff_t (*)(const void*, std::ptrdiff_t, void*, std::ptrdiff_t, int, int, int, void*,
			std::ptrdiff_t, Callback, void*, void*, std::ptrdiff_t, int);

		bool executable(std::string const& path)
		{
			struct stat info{};
			return !::stat(path.c_str(), &info) && S_ISREG(info.st_mode) && ::access(path.c_str(), X_OK) == 0;
		}

		Status external(std::string& command, std::string_view bytes, std::span<char> destination)
		{
			// Pass anonymous files to a path-based helper. Never leave installed
			// game resources in temporary directories or mix tool output into stdout.
			Fd input(::memfd_create("retinue-compressed", MFD_CLOEXEC));
			Fd output(::memfd_create("retinue-decoded", MFD_CLOEXEC));
			if (input.get() < 3 || output.get() < 3) return fail(Errc::io, "allocate decoder scratch");
			if (::write(input.get(), bytes.data(), bytes.size()) != ssize_t(bytes.size()))
				return fail(Errc::io, "write decoder input");
			auto source = "/proc/self/fd/" + std::to_string(input.get());
			auto target = "/proc/self/fd/" + std::to_string(output.get());
			auto length = std::to_string(destination.size());
			char size_arg[] = "--length", header[] = "--header", zero[] = "0", out_arg[] = "--output";
			char* args[]{
				command.data(), source.data(), size_arg, length.data(), header, zero, out_arg, target.data(), nullptr};
			int pass[]{input.get(), output.get()};
			auto status = session::run_tool(args, std::chrono::seconds(15), {-1, -1, -1}, pass);
			if (!status) return std::unexpected(status.error());
			if (*status != 0) return fail(Errc::decode, "external Oodle decoder failed");
			struct stat result{};
			if (::fstat(output.get(), &result) || result.st_size != off_t(destination.size()) ||
				::pread(output.get(), destination.data(), destination.size(), 0) != result.st_size)
				return fail(Errc::decode, "incorrect Oodle output length");
			return {};
		}
	} // namespace

	export class Decoder
	{
		void* library_ = nullptr;
		Decompress decompress_ = nullptr;
		std::string source_;
		std::optional<Status> loaded_;

		bool library(char const* name)
		{
			library_ = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
			if (!library_) return false;
			decompress_ = reinterpret_cast<Decompress>(::dlsym(library_, "OodleLZ_Decompress"));
			if (!decompress_)
			{
				::dlclose(library_);
				library_ = nullptr;
				return false;
			}
			source_ = name;
			return true;
		}

		Status locate()
		{
			if (auto* path = std::getenv("WFINSPECT_OODLE_LIBRARY"))
			{
				if (library(path)) return {};
				return fail(Errc::io, "could not load WFINSPECT_OODLE_LIBRARY");
			}
			if (auto* path = std::getenv("WFINSPECT_OODLE_COMMAND"))
			{
				source_ = path;
				if (executable(path)) return {};
				return fail(Errc::io, "WFINSPECT_OODLE_COMMAND is not executable");
			}
			std::error_code ec;
			if (auto const& self = session::installed_executable(); self)
			{
				auto bundled = std::filesystem::path(*self).parent_path().parent_path() / "libexec/unoodle";
				if (std::filesystem::exists(bundled, ec))
				{
					source_ = bundled.native();
					if (executable(source_)) return {};
					return fail(Errc::io, "bundled unoodle is not executable");
				}
			}
			if (library("liboo2corelinux64.so.9") || library("liboo2corelinux64.so")) return {};
			if (auto* env = std::getenv("PATH"))
			{
				std::string_view path(env);
				while (!path.empty())
				{
					auto sep = path.find(':');
					auto directory = path.substr(0, sep);
					if (directory.starts_with('/'))
					{
						source_ = std::string(directory) + "/unoodle";
						if (executable(source_)) return {};
					}
					if (sep == path.npos) break;
					path.remove_prefix(sep + 1);
				}
			}
			return fail(Errc::io, "Oodle decoder unavailable");
		}

	public:
		Decoder() = default;
		Decoder(Decoder const&) = delete;
		~Decoder()
		{
			if (library_) ::dlclose(library_);
		}

		Status load()
		{
			if (!loaded_) loaded_ = locate();
			return *loaded_;
		}

		char const* backend() const
		{
			return library_ ? "official-library" : "external-unoodle";
		}
		std::string const& source() const
		{
			return source_;
		}

		Status decode(std::string_view input, std::span<char> out)
		{
			if (input.empty() || out.empty()) return fail(Errc::decode, "empty compressed block");
			if (static_cast<unsigned char>(input.front()) == 0x8c)
			{
				if (auto ready = load(); !ready) return ready;
				if (!library_) return external(source_, input, out);
				auto n = decompress_(input.data(), input.size(), out.data(), out.size(), 1, 0, 0, nullptr, 0, nullptr,
					nullptr, nullptr, 0, 3);
				if (n != std::ptrdiff_t(out.size())) return fail(Errc::decode, "Oodle size mismatch");
			}
			else if (input.size() == out.size())
			{
				std::memcpy(out.data(), input.data(), out.size());
			}
			else if (lzf_decompress(input.data(), input.size(), out.data(), out.size()) != out.size())
			{
				return fail(Errc::decode, "invalid LZF block");
			}
			return {};
		}
	};
} // namespace retinue::warframe
