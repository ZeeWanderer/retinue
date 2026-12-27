module;
#include <array>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.cli.logs;
import retinue.daemon.storage.logs;
import retinue.document;
import retinue.journal;
import retinue.locations;
import retinue.paths;
import retinue.result;

namespace retinue::cli
{
	export struct LogEntries
	{
		std::optional<std::uint64_t> bytes;
		std::vector<journal::Event> entries;

		bool truncated() const
		{
			return bytes && *bytes > journal::limit;
		}
	};

	export struct LogReport
	{
		std::string application;
		std::string path;
		Result<LogEntries> result;
	};

	Result<LogEntries> recent(std::string const& path, unsigned count)
	{
		auto tail = journal::read_tail(path);
		if (!tail) return std::unexpected(tail.error());
		if (!tail->file) return LogEntries{};

		// Select complete lines in file order before decoding any of them.
		std::deque<std::string_view> lines;
		std::string_view remaining = tail->bytes;
		while (auto line = journal::next_line(remaining))
		{
			if (lines.size() == count) lines.pop_front();
			lines.push_back(*line);
		}
		LogEntries result;
		result.bytes = tail->file->st_size;
		for (auto line : lines)
		{
			auto event = journal::parse_event(line);
			if (!event) return std::unexpected(event.error());
			result.entries.push_back(std::move(*event));
		}
		return result;
	}

	export Result<std::vector<LogReport>> read_logs(std::string const& source, unsigned count, std::string const& file)
	{
		if (source != "daemon" && source != "companion" && source != "all")
			return fail(Errc::invalid, "expected daemon, companion or all");
		if (!count || count > 1000) return fail(Errc::invalid, "--lines must be 1 to 1000");
		if (!file.empty() && source == "all") return fail(Errc::invalid, "select daemon or companion with --file");

		std::vector<LogReport> reports;
		auto add = [&](std::string const& app, std::string const& path)
		{
			reports.emplace_back(app, path, recent(path, count));
		};
		if (!file.empty()) add(source, file);
		else
		{
			auto paths = session::Paths::discover();
			if (!paths) return std::unexpected(paths.error());
			if (source != "companion") add("daemon", (paths->state / "daemon.log").native());
			if (source != "daemon") add("companion", session::companion_log(*paths).native());
		}
		return reports;
	}

	export void write_logs(json::Object out, std::vector<LogReport> const& reports)
	{
		auto* logs = out.array("logs");
		for (auto& [app, path, result] : reports)
		{
			auto row = out.add(logs);
			row.text("application", app);
			row.text("path", path);
			auto policy = row.object("retention");
			auto files = app == "daemon" ? journal::daemon_files.size() : journal::companion_files.size();
			policy.number("rotation_bytes", journal::limit);
			policy.number("archives", files - 1);
			if (!result)
			{
				row.text("error", result.error().operation);
				continue;
			}
			row.flag("missing", !result->bytes);
			if (result->bytes)
			{
				row.number("bytes", *result->bytes);
				row.flag("truncated", result->truncated());
			}
			auto* entries = row.array("entries");
			for (auto& event : result->entries)
				yyjson_mut_arr_append(entries, yyjson_val_mut_copy(row.doc(), yyjson_doc_get_root(event.get())));
		}
	}
} // namespace retinue::cli
