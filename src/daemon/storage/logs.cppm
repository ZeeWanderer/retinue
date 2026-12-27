module;
#include <algorithm>
#include <array>
#include <cerrno>
#include <expected>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <yyjson.h>

export module retinue.daemon.storage.logs;
import retinue.datasets;
import retinue.document;
import retinue.journal;
import retinue.loop;
import retinue.player.archive;
import retinue.result;

namespace retinue::journal
{
	using Text = std::string_view;

	// Retained files in producer order, with the active log last.
	export inline constexpr std::array daemon_files{".1", ".0", ""};
	export inline constexpr std::array companion_files{".1", ""};

	export struct Tail
	{
		std::optional<struct stat> file;
		std::string bytes;
	};

	export Result<Tail> read_tail(std::string const& path)
	{
		session::Fd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW));
		if (fd.get() < 0)
		{
			if (errno == ENOENT) return Tail{};
			return fail(Errc::io, "open event log", errno);
		}
		struct stat file{};
		if (::fstat(fd.get(), &file)) return fail(Errc::io, "inspect event log", errno);
		if (!S_ISREG(file.st_mode) || file.st_size < 0 || file.st_uid != ::geteuid() || file.st_nlink != 1 ||
			(file.st_mode & 0022))
			return fail(Errc::invalid, "unsafe event log");

		// Include the preceding byte to distinguish a complete first line at the boundary.
		auto first = std::max<off_t>(0, file.st_size - off_t(limit) - 1);
		Tail tail{file, {}};
		auto& bytes = tail.bytes;
		bytes.resize(file.st_size - first);
		for (std::size_t at = 0; at < bytes.size();)
		{
			auto n = ::pread(fd.get(), bytes.data() + at, bytes.size() - at, first + at);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "read event log");
			at += n;
		}
		if (bytes.size() > limit)
		{
			auto newline = bytes.find('\n');
			if (newline == bytes.npos) return fail(Errc::decode, "no complete line in event log tail");
			bytes.erase(0, newline + 1);
		}
		// The active writer may not have committed its last line yet.
		bytes.resize(bytes.rfind('\n') + 1);
		return tail;
	}

	export std::optional<Text> next_line(Text& remaining)
	{
		while (!remaining.empty())
		{
			auto end = remaining.find('\n');
			if (end == remaining.npos) break;
			auto line = remaining.substr(0, end);
			remaining.remove_prefix(end + 1);
			if (line.ends_with('\r')) line.remove_suffix(1);
			if (!line.empty()) return line;
		}
		return {};
	}

	std::string normalized(Text line)
	{
		if (auto first = line.find_first_not_of(" \t\r"); first != line.npos && line[first] == '{')
		{
			auto record = player::archive::sanitize(line);
			// Never fall back to exposing a structured record as plaintext.
			if (record.empty()) return R"({"event":"log.unreadable","level":"warn","message":"[redacted]"})";
			return record;
		}
		json::Document doc;
		json::Object row(doc, doc.root);
		auto space = line.find(' ');
		if (space != line.npos)
		{
			auto rest = line.substr(space + 1);
			auto colon = rest.find(':');
			if (colon != rest.npos && colon > 0 && colon <= 16)
			{
				auto level = rest.substr(0, colon);
				constexpr Text levels[] = {
					"debug", "info", "notice", "warning", "warn", "error", "critical", "alert", "emergency"};
				if (auto date = service::query::timestamp(line.substr(0, space));
					date && std::ranges::contains(levels, level))
				{
					row.number("timestamp_ms", *date);
					row.text("event", "daemon.log");
					row.text("level", level);
					line = rest.substr(colon + 1);
					while (line.starts_with(' ')) line.remove_prefix(1);
				}
			}
		}
		row.text("message", line);
		auto encoded = doc.encode();
		return encoded ? player::archive::sanitize(*encoded) : std::string{};
	}

	export using Event = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

	export Result<Event> parse_event(Text line)
	{
		if (line.size() > 65536) return fail(Errc::decode, "event log entry too large");
		auto bytes = normalized(line);
		Event doc(yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		if (!doc) return fail(Errc::decode, "decode event log entry");
		return doc;
	}
} // namespace retinue::journal
