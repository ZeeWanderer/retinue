module;
#include <array>
#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

export module retinue.cli.gui;
import retinue.result;
import retinue.paths;
import retinue.launch;
import retinue.files;
import retinue.xdg;

namespace retinue::cli
{
	namespace
	{
		namespace fs = std::filesystem;
		struct Icon
		{
			fs::path source, target;
			std::string bytes;
		};

		bool managed(std::string const& contents)
		{
			// The pre-C++ installer did not write an ownership marker.
			return contents.contains("\nX-Retinue-Launcher=wfgui\n") ||
			       (contents.starts_with(
						"[Desktop Entry]\nType=Application\nName=wfgui\nComment=Warframe companion and planner\n") &&
					   contents.contains("\nIcon=wfgui\n") && contents.contains("\nStartupWMClass=wfgui\n"));
		}

		Status remove_file(fs::path const& file)
		{
			if (::unlink(file.c_str()) && errno != ENOENT) return fail(Errc::io, "remove launcher file", errno);
			return {};
		}
	} // namespace

	export enum class GuiAction
	{
		status,
		install,
		uninstall
	};

	export struct GuiStatus
	{
		std::filesystem::path desktop, binary, icon, preferences;
		std::string_view state;
		bool available;
	};

	export Result<GuiStatus> gui(GuiAction action)
	{
		auto paths = session::Paths::discover();
		if (!paths) return std::unexpected(paths.error());
		auto const& exe = session::installed_executable();
		if (!exe) return std::unexpected(exe.error());
		auto bin = fs::path(*exe).parent_path();
		auto resources = bin.parent_path() / "share/retinue/wfgui/app";
		auto theme = paths->applications.parent_path() / "icons/hicolor";
		GuiStatus report{paths->applications / "wfgui.desktop", bin / "wfgui", theme / "scalable/apps/wfgui.svg",
			paths->config / "games/warframe/gui.json", "not installed", false};
		std::error_code ec;
		report.available = fs::is_regular_file(report.binary, ec) && ::access(report.binary.c_str(), X_OK) == 0;
		auto current = xdg::existing(report.desktop);
		if (!current) return std::unexpected(current.error());
		if (*current && !managed(**current))
		{
			if (action != GuiAction::status) return fail(Errc::invalid, "wfgui.desktop belongs to another application");
			report.state = "unmanaged";
			return report;
		}
		if (!*current && action != GuiAction::install) return report;

		std::vector<Icon> icons{{resources / "wfgui.svg", report.icon, {}}};
		for (int size : {16, 24, 32, 48, 64, 128, 256, 512})
		{
			auto n = std::to_string(size);
			icons.emplace_back(resources / ("wfgui-" + n + ".png"), theme / (n + "x" + n) / "apps/wfgui.png");
		}
		if (action == GuiAction::uninstall)
		{
			for (auto& icon : icons)
			{
				if (auto ok = remove_file(icon.target); !ok) return std::unexpected(ok.error());
			}
			if (auto ok = remove_file(report.desktop); !ok) return std::unexpected(ok.error());
			return report;
		}

		auto command = xdg::executable(report.binary);
		if (!command) return std::unexpected(command.error());
		auto entry = "[Desktop Entry]\nType=Application\nName=Retinue for Warframe\n"
		             "Comment=Warframe companion and planner\nExec=" +
		             *command +
		             "\nIcon=wfgui\nTerminal=false\nCategories=Game;\nKeywords=Warframe;relics;inventory;mastery;\n"
		             "StartupWMClass=wfgui\nX-GNOME-UsesNotifications=true\nX-Retinue-Launcher=wfgui\n";
		if (!report.available)
		{
			if (action == GuiAction::install)
				return fail(Errc::io, "wfgui is missing or not executable beside retinue");
			report.state = "application missing";
			return report;
		}
		bool matches = *current && **current == entry;
		for (auto& icon : icons)
		{
			auto source = files::read(icon.source, 4u << 20);
			if (!source || source->empty())
			{
				if (action == GuiAction::install) return fail(Errc::io, "wfgui icon set is incomplete");
				report.state = "icons missing";
				return report;
			}
			icon.bytes = std::move(*source);
			auto existing = xdg::existing(icon.target);
			if (!existing) return std::unexpected(existing.error());
			if (*existing && **existing != icon.bytes && !*current)
				return fail(Errc::invalid, "unmanaged wfgui icon already exists");
			matches = matches && *existing && **existing == icon.bytes;
		}
		if (action == GuiAction::install && !matches)
		{
			for (auto& icon : icons)
			{
				if (auto ok = xdg::install(icon.target, icon.bytes); !ok) return std::unexpected(ok.error());
			}
			if (auto ok = xdg::install(report.desktop, entry); !ok) return std::unexpected(ok.error());
			matches = true;
		}
		report.state = matches ? "installed" : "needs update";
		return report;
	}
} // namespace retinue::cli
