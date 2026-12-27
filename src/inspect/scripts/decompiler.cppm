module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <utf8_range.h>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.decompiler;
import retinue.tool;
import retinue.launch;
import retinue.warframe.scripts;
import retinue.inspect.files;

namespace retinue::inspect
{
	namespace
	{
		constexpr std::string_view name = "wf-luau-decompiler";

		Result<std::string> helper()
		{
			auto executable = [](std::string const& path)
			{
				struct stat info{};
				return ::stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && ::access(path.c_str(), X_OK) == 0;
			};
			if (auto* path = std::getenv("WFINSPECT_LUAU_DECOMPILER"))
			{
				if (executable(path)) return std::string(path);
				return fail(Errc::io, "WFINSPECT_LUAU_DECOMPILER is not executable");
			}
			if (auto self = session::installed_executable())
			{
				auto tool = std::filesystem::path(*self).parent_path() / name;
				if (executable(tool.native())) return tool.native();
			}
			if (auto* env = std::getenv("PATH"))
			{
				std::string_view path(env);
				while (!path.empty())
				{
					auto end = path.find(':');
					auto folder = path.substr(0, end);
					if (folder.starts_with('/'))
					{
						auto tool = std::filesystem::path(folder) / name;
						if (executable(tool.native())) return tool.native();
					}
					if (end == path.npos) break;
					path.remove_prefix(end + 1);
				}
			}
			return fail(Errc::io, "wf-luau-decompiler not found; set WFINSPECT_LUAU_DECOMPILER");
		}

		Result<std::string> capture(int fd, std::size_t limit)
		{
			if (::lseek(fd, 0, SEEK_SET) < 0) return fail(Errc::io, "seek helper output");
			return files::read(fd, limit);
		}

		bool accepts(yyjson_val* descriptor)
		{
			return yyjson_get_uint(yyjson_obj_get(descriptor, "protocol")) == 1 &&
			       files::string(yyjson_obj_get(descriptor, "tool")) == name;
		}
	} // namespace

	export struct Decompiler
	{
		bool available{};
		std::optional<std::string> path, version;
		std::optional<std::uint64_t> protocol;
		std::string_view error;
	};

	export Decompiler decompiler_status()
	{
		Decompiler info;
		auto path = helper();
		if (!path)
		{
			info.error = path.error().operation;
			return info;
		}
		info.path = std::move(*path);
		session::Fd output(::memfd_create("luau-description", MFD_CLOEXEC));
		if (output.get() < 3)
		{
			info.error = "prepare decompiler probe";
			return info;
		}
		char describe[] = "--describe";
		char* args[]{info.path->data(), describe, nullptr};
		auto rc = session::run_tool(args, std::chrono::seconds(3), {-1, output.get(), -1});
		if (!rc || *rc)
		{
			info.error = rc ? "decompiler probe failed" : rc.error().operation;
			return info;
		}
		info.available = true;
		auto data = capture(output.get(), 65536);
		auto json = files::json(data ? std::string_view(*data) : std::string_view{});
		auto* root = yyjson_doc_get_root(json.get());
		auto* version = yyjson_obj_get(root, "version");
		auto* protocol = yyjson_obj_get(root, "protocol");
		if (!yyjson_is_uint(protocol) || !yyjson_is_str(version) || !yyjson_is_str(yyjson_obj_get(root, "tool")))
		{
			info.error = "invalid helper description";
			return info;
		}
		info.version = files::string(version);
		info.protocol = yyjson_get_uint(protocol);
		if (!accepts(root)) info.error = "expected wf-luau-decompiler protocol 1";
		return info;
	}

	export Result<std::string> decompile(
		std::string_view bytes, warframe::scripts::Profile const& profile, warframe::scripts::Chunk const& chunk)
	{
		auto path = helper();
		if (!path) return std::unexpected(path.error());
		std::vector<std::string> words{*path};
		for (auto& [value, symbol] : profile.symbols)
		{
			words.emplace_back("--symbol");
			words.push_back(std::format("{:08x}={}", value, symbol));
		}
		words.insert(words.end(), {"-", "--diagnostics", "json"});
		std::vector<char*> args;
		for (auto& arg : words) args.push_back(arg.data());
		args.push_back(nullptr);

		// Keep stdout and the protocol diagnostic independent without risking
		// backpressure deadlocks when the helper emits a large source listing.
		session::Fd input(::memfd_create("luau-bytecode", MFD_CLOEXEC));
		session::Fd output(::memfd_create("luau-text", MFD_CLOEXEC));
		session::Fd report(::memfd_create("luau-report", MFD_CLOEXEC));
		if (input.get() < 3 || output.get() < 3 || report.get() < 3 || !files::output(bytes, input.get()) ||
			::lseek(input.get(), 0, SEEK_SET) < 0)
			return fail(Errc::io, "prepare decompiler files");
		auto rc = session::run_tool(args.data(), std::chrono::seconds(60), {input.get(), output.get(), report.get()});
		if (!rc) return std::unexpected(rc.error());
		auto diagnostic = capture(report.get(), 1 << 20);
		if (!diagnostic) return std::unexpected(diagnostic.error());
		std::string_view line(*diagnostic);
		line = line.substr(0, line.find_last_not_of(" \n\r\t") + 1);
		auto json = files::json(line.substr(line.rfind('\n') + 1));
		auto* status = yyjson_doc_get_root(json.get());
		if (!accepts(status)) return fail(Errc::decode, "invalid wf-luau-decompiler protocol");
		if (*rc || !yyjson_is_true(yyjson_obj_get(status, "ok")))
			return fail(Errc::decode, "Warframe Luau decompiler failed");
		auto body = capture(output.get(), 128 << 20);
		if (!body) return std::unexpected(body.error());
		if (!utf8_range_IsValid(body->data(), body->size())) return fail(Errc::decode, "invalid UTF-8 from decompiler");
		auto header = std::format("-- Warframe Luau v9 adapter {}\n", profile.id);
		auto unresolved =
			std::ranges::count_if(chunk.atoms, [&](auto& pair) { return !profile.symbols.contains(pair.first); });
		if (unresolved)
			header += std::format("-- {} unresolved atom identifier(s) preserved as __wf_atom_XXXXXXXX\n", unresolved);
		return header + *body;
	}
} // namespace retinue::inspect
