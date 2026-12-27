module;
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.service;
import retinue.compute;
import retinue.daemon.documents_p;
import retinue.daemon.jobs;
import retinue.daemon.products;
import retinue.daemon.query;
import retinue.daemon.reads;
import retinue.daemon.storage.logs;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.document;
import retinue.journal;
import retinue.result;

namespace retinue::service
{
	namespace
	{
		using Text = std::string_view;
		using namespace std::string_view_literals;
		using query::Cell;

		std::string warning_line(Text event, Text message)
		{
			using namespace std::chrono;
			json::Document doc;
			json::Object row(doc, doc.root);
			row.number("timestamp_ms", duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
			row.text("version", RETINUE_VERSION);
			row.text("level", "warn");
			row.text("event", event);
			row.text("message", message);
			auto data = doc.encode();
			return data ? *data + "\n" : std::string{};
		}

		void append(std::string const& path, Text lines)
		{
			if (!lines.empty() && !journal::append(path, journal::Rotation::two, lines))
				std::fputs("Unable to save daemon events\n", stderr);
		}

		struct Source
		{
			Text application;
			std::string path;
			Result<journal::Tail> tail;
			explicit Source(Text app, std::string name)
				: application(app), path(std::move(name)), tail(journal::read_tail(path))
			{
			}

			Text bytes() const
			{
				if (tail) return tail->bytes;
				// Keep the remaining files searchable without hiding gaps.
				return R"({"event":"log.unavailable","level":"warn","message":"Cannot read journal"})"
					   "\n";
			}

			bool same_file() const
			{
				if (!tail) return true;
				auto& file = tail->file;
				struct stat current{};
				if (::lstat(path.c_str(), &current)) return errno == ENOENT && !file;
				return file && current.st_dev == file->st_dev && current.st_ino == file->st_ino &&
				       current.st_size >= file->st_size;
			}
		};

		struct Snapshot
		{
			std::vector<Source> tails;
			std::optional<Fault> error;
		};

		Snapshot snapshot(std::string const& daemon, std::string const& companion, Answer const& barrier)
		{
			if (!barrier) return {{}, barrier.error()};
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				Snapshot data;
				for (auto suffix : journal::daemon_files) data.tails.emplace_back("daemon", daemon + suffix);
				for (auto suffix : journal::companion_files) data.tails.emplace_back("companion", companion + suffix);
				bool readable{}, failed{};
				for (auto& part : data.tails)
				{
					if (!part.tail) failed = true;
					else if (!part.tail->bytes.empty()) readable = true;
				}
				if (failed && !readable) return {{}, Fault::storage};
				// A rotation must not present the same event at two different paths.
				if (std::ranges::all_of(data.tails, &Source::same_file)) return data;
			}
			return {{}, Fault::conflict};
		}

		struct Entry
		{
			Source const& source;
			std::string id;
			journal::Event document;
			std::uint64_t timestamp;
		};

		Answer events(compute::Team& team, ReadDataset const& op, std::uint64_t epoch, Snapshot const& data)
		{
			if (data.error) return std::unexpected(*data.error);
			std::string identity;
			for (auto& part : data.tails)
				identity += std::format("{}:{};", content_revision(part.path), content_revision(part.bytes()));
			query::Scan scan(op, {epoch, content_revision(identity)});
			if (auto fault = scan.fault()) return std::unexpected(*fault);
			std::vector<Entry> rows;
			for (auto& part : data.tails)
			{
				Text remaining = part.bytes();
				unsigned index{};
				while (auto line = journal::next_line(remaining))
				{
					if (!(rows.size() % 128) && team.cancelled()) return std::unexpected(Fault::expired);
					if (rows.size() == 65536) return std::unexpected(Fault::storage);
					auto doc = journal::parse_event(*line);
					if (!doc) return std::unexpected(Fault::storage);
					auto* time = yyjson_obj_get(yyjson_doc_get_root(doc->get()), "timestamp_ms");
					rows.push_back(
						{part, std::format("{}:{}", part.path, ++index), std::move(*doc), yyjson_get_uint(time)});
				}
			}
			// Keep the producer's order for ties and lines with no known time.
			std::vector<Entry const*> order;
			order.reserve(rows.size());
			for (auto& row : rows) order.push_back(&row);
			if (scan.ordering().empty())
				std::stable_sort(
					order.begin(), order.end(), [](auto* a, auto* b) { return a->timestamp > b->timestamp; });
			query::Documents documents;
			return query::read_fields(team, op, scan, order,
				[&](Entry const* row, query::Field const& field) -> Cell
				{
					auto key = field.name;
					if (key == "id") return Text(row->id);
					if (key == "application") return row->source.application;
					if (key == "path") return Text(row->source.path);
					auto* root = yyjson_doc_get_root(row->document.get());
					if (key == "data" || key.starts_with("data.")) return documents.value(root, key);
					auto* value = yyjson_obj_getn(root, key.data(), key.size());
					if (key == "timestamp_ms") return yyjson_is_uint(value) ? Cell(row->timestamp) : Cell{};
					if (yyjson_is_str(value)) return Text(yyjson_get_str(value), yyjson_get_len(value));
					if (key == "message") return "[redacted]"sv;
					return {};
				});
		}
	} // namespace

	void Warframe::log_paths(std::string const& root, bool managed)
	{
		daemon_log_ = root + "/daemon.log";
		companion_log_ = root + "/games/warframe/companion.log";
		if (managed)
			if (auto* path = std::getenv("WFCOMPANION_LOG"); path && *path == '/') companion_log_ = path;
	}

	void Warframe::warning(char const* event, char const* message)
	{
		std::fprintf(stderr, "Warframe: %s\n", message);
		writes_.accept(
			[path = daemon_log_, line = warning_line(event, message)](Store&) -> Answer
			{
				append(path, line);
				return Receipt{};
			},
			[](Answer) {});
	}

	void Warframe::report(ReportHealth health)
	{
		std::string lines;
		for (auto& check : health.checks)
			if (check.passed == false) lines += warning_line(check.name, check.detail);
		writes_.accept(
			[path = daemon_log_, lines = std::move(lines), health = std::move(health)](Store& db)
			{
				append(path, lines);
				return db.record(Game::warframe, health);
			},
			[](Answer) {});
	}

	void Warframe::logs(Ticket id, ReadDataset op)
	{
		compute::Graph graph;
		// Order after accepted warnings, but never hold the writer during file I/O or scanning.
		auto ready = jobs_.reactor<Answer>(graph,
			[this](auto done)
			{
				writes_.accept([](Store&) -> Answer { return Receipt{}; },
					[done = std::move(done)](Answer result) mutable { done(std::move(result)); });
			});
		auto files =
			graph.blocking([daemon = daemon_log_, companion = companion_log_](std::stop_token, Answer const& result)
				{ return snapshot(daemon, companion, result); }, ready);
		auto page = graph.produce([op = std::move(op), epoch = epoch_](compute::Team& team, Snapshot const& data)
			{ return events(team, op, epoch, data); }, files);
		reads_.submit(id, std::move(graph), page);
	}
} // namespace retinue::service
