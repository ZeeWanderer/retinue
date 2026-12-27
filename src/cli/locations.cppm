module;
#include <cstdlib>
#include <deque>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

export module retinue.cli.locations;
import retinue.paths;
import retinue.launch;
import retinue.locations;

namespace retinue::cli
{
	namespace fs = std::filesystem;
	export struct Link
	{
		fs::path path, target;
	};
	export struct LocalPath
	{
		session::ManagedPath entry;
		std::string_view status;
		std::string_view type{};
		std::vector<Link> links;
	};
	export struct OwnerPaths
	{
		std::string_view app;
		std::vector<LocalPath> paths;
	};

	static std::string_view file_type(fs::file_type type)
	{
		switch (type)
		{
		case fs::file_type::regular: return "file";
		case fs::file_type::directory: return "directory";
		case fs::file_type::socket: return "socket";
		case fs::file_type::fifo: return "pipe";
		default: return "other";
		}
	}

	// Resolve components in filesystem order. In particular, ".." after a
	// symlink belongs to its target and cannot be normalized in advance.
	static void inspect(LocalPath& row)
	{
		std::error_code ec;
		auto path = fs::absolute(row.entry.path, ec);
		if (ec) return;
		auto* env = std::getenv("HOME");
		fs::path home = env && *env == '/' ? env : "/";
		auto remaining = path.lexically_relative(home);
		auto current = home;
		if (remaining.empty() || *remaining.begin() == "..")
		{
			current = path.root_path();
			remaining = path.relative_path();
		}
		std::deque<fs::path> pending(remaining.begin(), remaining.end());
		while (!pending.empty())
		{
			auto next = current / pending.front();
			pending.pop_front();
			auto info = fs::symlink_status(next, ec);
			if (info.type() == fs::file_type::not_found)
			{
				row.status = "missing";
				return;
			}
			if (ec) return;
			if (!fs::is_symlink(info))
			{
				current = next;
				continue;
			}
			if (row.links.size() == 40)
			{
				row.status = "too many links";
				return;
			}
			auto target = fs::read_symlink(next, ec);
			if (ec) return;
			row.links.emplace_back(next, current / target);
			if (target.is_absolute()) current = target.root_path();
			auto parts = target.relative_path();
			pending.insert(pending.begin(), parts.begin(), parts.end());
		}
		auto status = fs::status(current, ec);
		if (!ec)
		{
			row.status = "present";
			row.type = file_type(status.type());
		}
	}

	export Result<std::vector<OwnerPaths>> inspect_locations(std::string_view owner, std::string socket)
	{
		auto roots = session::Paths::discover();
		if (!roots) return std::unexpected(roots.error());
		std::vector<OwnerPaths> result;
		for (auto app : session::owners)
		{
			if (!owner.empty() && app != owner) continue;
			auto& out = result.emplace_back(app);
			for (auto& path : session::locations(*roots, app, socket))
				inspect(out.paths.emplace_back(path, "inaccessible"));
		}
		if (result.empty()) return fail(Errc::invalid, "unknown application; run retinue paths to list owners");
		return result;
	}

	export Result<session::SetupReport> steam_setup(bool warframe, bool restore, bool preview, std::string account)
	{
		auto roots = session::Paths::discover();
		if (!roots) return std::unexpected(roots.error());
		auto const& exe = session::installed_executable();
		if (!exe) return std::unexpected(exe.error());
		auto bin = fs::path(*exe).parent_path() / (warframe ? "wfcompanion" : "poe2companion");
		auto receipt = session::launch_receipt(*roots, warframe ? "warframe" : "poe2");
		return session::configure_steam(
			{warframe ? 230410u : 2694490u, bin.native(), receipt.native(), account, restore, preview});
	}
} // namespace retinue::cli
