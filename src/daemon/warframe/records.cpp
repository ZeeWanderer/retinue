module;
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/stat.h>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.daemon.warframe.service;
import retinue.compute;
import retinue.daemon.documents_p;
import retinue.daemon.files;
import retinue.daemon.jobs;
import retinue.daemon.products;
import retinue.daemon.query;
import retinue.daemon.reads;
import retinue.daemon.sessions;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.catalog;
import retinue.daemon.warframe.projections;
import retinue.document;

namespace retinue::service
{
	namespace
	{
		using Text = std::string_view;
		using query::Cell;
		using namespace std::string_view_literals;

		std::string provider(ImageSource source)
		{
			switch (source)
			{
			case ImageSource::wf_market: return "market";
			case ImageSource::wf_catalog: return "wfcd";
			case ImageSource::wf_level: return "mastery";
			case ImageSource::poe_cdn: return {};
			}
			return {};
		}

		Cell optional_text(Text value)
		{
			return value.empty() ? Cell{} : Cell{value};
		}

		Answer incidents_page(
			compute::Team& team, ReadDataset const& op, std::uint64_t epoch, HistoryRecords const& rows)
		{
			return query::read(team, op, {epoch, rows.revision}, rows.issues,
				[](HistoryRecords::Incident const& row)
				{
					auto& v = row.issue;
					return std::array<Cell, 9>{v.name.starts_with("service.") ? "daemon"sv : "companion"sv, v.name,
						v.build, v.detail, v.first * 1000, v.last * 1000, v.count, row.resolved.has_value(),
						row.resolved ? Cell{*row.resolved * 1000} : Cell{}};
				});
		}

		struct PoolReport
		{
			Text state;
			std::string json;
			std::uint64_t updated{}, revision{};
		};

		PoolReport read_metadata(std::string const& path)
		{
			std::error_code ec;
			if (std::filesystem::symlink_status(path, ec).type() == std::filesystem::file_type::not_found)
				return {"empty", {}};
			// Read the mtime from the opened file. A replacement may already occupy the path.
			struct stat file{};
			auto bytes = read_regular(path, max_request, &file);
			auto pools = inspect_pool_cache(bytes);
			if (!pools) return {"unreadable", {}};
			json::Document doc;
			json::Object root(doc, doc.root);
			root.text("executable_sha256", pools->build);
			auto sizes = root.object("pools");
			sizes.number("suits", pools->suits.size());
			sizes.number("primaries", pools->primaries.size());
			sizes.number("secondaries", pools->secondaries.size());
			sizes.number("melees", pools->melees.size());
			auto json = doc.encode();
			if (!json) return {"unreadable", {}};
			auto updated = std::uint64_t(file.st_mtim.tv_sec) * 1000 + file.st_mtim.tv_nsec / 1000000;
			return {"cached", std::move(*json), updated, content_revision(bytes)};
		}

		struct CaptureRow
		{
			Text source, name, state;
			bool current;
			std::uint64_t time;
			CaptureStatus const* job;
			yyjson_val* data;
		};

		Answer captures_page(compute::Team& team, ReadDataset const& op, HistoryRecords const& history,
			Projections::Sources const& sources, PoolReport const& metadata, session::ProcessId process, Text active)
		{
			auto parse = [](Text bytes)
			{
				return std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
					yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
			};
			auto info = parse(metadata.json);
			auto report = parse(sources.data ? Text{*sources.data} : ""sv);
			std::vector<CaptureRow> rows;
			auto* root = yyjson_doc_get_root(report.get());
			if (auto* collector = yyjson_obj_get(root, "collector"); yyjson_is_obj(collector))
			{
				auto* game = yyjson_obj_get(root, "game");
				auto* started = yyjson_obj_get(game, "start_ticks");
				bool current = process.pid > 0 && !yyjson_is_false(yyjson_obj_get(game, "running")) &&
				               yyjson_get_uint(yyjson_obj_get(game, "pid")) == std::uint64_t(process.pid) &&
				               (!started || yyjson_get_uint(started) == process.started);
				auto timestamp = yyjson_get_uint(yyjson_obj_get(collector, "last_observed_at"));
				rows.push_back({"collector", "Collectors", "reported", current, timestamp, nullptr, collector});
			}
			using namespace std::chrono;
			auto now = std::uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
			bool expired = false;
			for (auto& row : history.captures)
			{
				auto& job = row.status;
				bool current = process.pid > 0 && job.job == active;
				// The live companion owns its monotonic deadline. Derive expiry only for
				// abandoned requests, without inventing a completion or overwriting a result.
				bool elapsed = !current && job.state == "armed" && job.expires_ms && job.expires_ms <= now;
				expired |= elapsed;
				rows.push_back({row.result ? "capture_result" : "capture",
					row.result ? "Relic reward result" : "Relic reward request",
					elapsed ? "expired"sv : Text(job.state), current, row.updated_ms, &job, nullptr});
			}
			rows.push_back({"game_metadata", "Game metadata cache", metadata.state, false, metadata.updated, nullptr,
				yyjson_doc_get_root(info.get())});
			auto version = content_revision(std::format("{}:{}:{}:{}:{}:{}:{}:{}:{}:{}", history.revision,
				sources.cursor.revision, process.pid, process.started, metadata.state, metadata.updated,
				metadata.revision, expired, active, history.equipment_error));
			query::Scan scan(op, {sources.cursor.epoch, version});
			if (auto fault = scan.fault()) return std::unexpected(*fault);
			query::Documents documents;
			return query::read_fields(team, op, scan, rows,
				[&](CaptureRow const& row, query::Field const& field) -> Cell
				{
					auto key = field.name;
					if (key == "source") return row.source;
					if (key == "name") return row.name;
					if (key == "current") return row.current;
					if (key == "state") return row.state;
					if (key == "updated_ms") return row.time ? Cell{row.time} : Cell{};
					if (key == "data" || key.starts_with("data.")) return documents.value(row.data, key);
					if (row.source == "game_metadata")
					{
						if (key == "error") return optional_text(history.equipment_error);
						if (key == "revision" && metadata.revision) return metadata.revision;
					}
					if (!row.job) return {};
					if (key == "job") return row.job->job;
					if (key == "expires_ms" && row.job->expires_ms) return row.job->expires_ms;
					if (key == "directory") return optional_text(row.job->directory);
					if (key == "error") return optional_text(row.job->error);
					if (row.source != "capture_result") return {};
					if (key == "elapsed_ms") return row.job->elapsed_ms;
					if (key == "read_bytes") return row.job->read_bytes;
					if (key == "written_bytes") return row.job->written_bytes;
					return {};
				});
		}
		struct Gap
		{
			Text name, collection;
		};

		Result<ResolutionAudit> audit(
			compute::Team& team, Stock const& stock, ItemIndex const& items, ModPin const& mods, ModPin const& arcanes)
		{
			if ((mods && mods->version != items.version) || (arcanes && arcanes->version != items.version))
				return fail(Errc::invalid, "mixed equipment sources");
			ResolutionAudit result;
			result.revision = content_revision(
				std::format("{}:{}:{}", items.revision, mods ? mods->revision : 0, arcanes ? arcanes->revision : 0));
			std::map<std::tuple<Text, Text, Text>, Gap> gaps;
			auto inspect = [&](Text path, Text name, Text image, Text collection, Text scope)
			{
				if (path.empty()) return;
				Gap info{name, collection};
				if (name.empty() || name == path) gaps.try_emplace(std::tuple{"friendly_name"sv, path, scope}, info);
				if (image.empty()) gaps.try_emplace(std::tuple{"asset"sv, path, scope}, info);
			};
			auto equipment = [&](Text path, Text collection, Text scope)
			{
				auto item = items.definitions.find(path);
				if (item == items.definitions.end()) return inspect(path, {}, {}, collection, scope);
				auto& def = *item->second;
				inspect(path, def.name, def.image, def.category.empty() ? collection : Text{def.category}, scope);
			};
			auto upgrade = [&](Text path, Text scope)
			{
				if (path.empty()) return;
				for (auto* source : {mods.get(), arcanes.get()})
				{
					if (!source) continue;
					auto found = source->entries.find(path);
					if (found != source->entries.end())
						return inspect(path, found->second.name, found->second.image,
							source == mods.get() ? "mods" : "arcanes", scope);
				}
				inspect(path, {}, {}, "upgrades", scope);
			};
			if (stock.instances)
				for (auto& [_, piece] : stock.instances->rows)
				{
					if (team.cancelled()) return fail(Errc::cancelled, "player audit cancelled");
					equipment(piece.item, piece.collection, "build");
					for (auto& config : piece.configs)
						for (auto& slot : config.upgrades) upgrade(slot.item, "build");
				}
			if (stock.equipment)
				for (auto& [path, facts] : *stock.equipment)
					equipment(path, "equipment", facts.owned ? "inventory" : "mastery");
			if (stock.upgrades)
				for (auto& [_, row] : stock.upgrades->rows) upgrade(row.item, "inventory");
			// Counts also include currencies and flags with no item descriptor.
			// Only audit them where a projected item or component actually uses them.
			for (auto& [path, def] : items.definitions)
			{
				if (team.cancelled()) return fail(Errc::cancelled, "player audit cancelled");
				if (stock.counts.contains(path)) equipment(path, "items", "inventory");
				for (auto& part : def->parts)
				{
					if (!stock.counts.contains(part.item)) continue;
					if (items.definitions.contains(part.item)) equipment(part.item, "components", "foundry");
					else inspect(part.item, part.name, part.image, "components", "foundry");
				}
			}
			for (auto& [key, v] : gaps)
			{
				auto& [kind, path, scope] = key;
				result.issues.push_back({std::string(scope), std::string(kind), std::string(path), std::string(v.name),
					std::string(v.collection), kind == "asset" ? "No artwork descriptor" : "No friendly name",
					std::string(v.name.empty() ? path : v.name), "metadata", "wfcd", items.version});
			}
			return result;
		}

		// Observations delimit diagnostic streams. Within a stream the revision
		// still depends on the ordered store snapshot and local health flags.
		std::uint64_t diagnostic_epoch(std::uint64_t service, Stock const* data)
		{
			if (!data) return service;
			return content_revision(std::format("{}:{}:{}", service, data->cursor.epoch, data->cursor.revision));
		}

		Answer resolution_rows(compute::Team& team, ReadDataset const& op, Cursor cursor, ResolutionRecords const& rows)
		{
			auto answer = query::read(team, op, cursor, rows.issues,
				[](ResolutionIssue const& row)
				{
					return std::array<Cell, 13>{row.kind, row.identity, optional_text(row.name), row.collection,
						row.scope, row.fallback, row.reason, optional_text(row.catalog), optional_text(row.category),
						optional_text(row.attempts), row.count, row.first, row.last};
				});
			if (answer && rows.stale_ms)
				if (auto* page = std::get_if<DatasetPage>(&*answer)) page->stale_observed_ms = rows.stale_ms;
			return answer;
		}
	} // namespace

	void Warframe::fetched(ReadImage const& image, Answer const& outcome)
	{
		auto source = provider(image.source);
		std::string identity = source + ":" + image.name;
		ResolutionIssue issue{"asset_fetch:" + identity, "asset_fetch", identity, image.name, source, {}, image.name,
			"artwork", source, {}};
		if (!outcome) issue.reason = outcome.error() == Fault::storage ? "Cannot save artwork" : "Artwork unavailable";
		writes_.acquired(std::move(issue));
	}

	void Warframe::decoded(Ticket id, bool companion, ReportArtwork batch)
	{
		std::vector<ResolutionIssue> issues;
		for (auto& row : batch.results)
		{
			auto source = provider(row.source);
			issues.push_back({companion ? "client:wfcompanion" : "client:wfgui", "asset_decode",
				source + ":" + row.name, row.name, source, row.decoded ? "" : "Image decoding failed",
				companion ? row.name : "placeholder", companion ? "companion" : "gui", source, {}});
		}
		writes_.accept([issues = std::move(issues)](Store& db) { return db.artwork(issues); },
			[this, id](Answer result) { publish_(id, std::move(result)); });
	}

	void Warframe::resolution_page(ResolutionAudit result, std::shared_ptr<Stock const> data, std::uint64_t generation)
	{
		auto batch = std::exchange(diagnostic_waiters_, {});
		if (batch.empty()) return;
		auto current = [this, data, generation]
		{
			return generation == diagnostic_generation_ && data == player_.inventory();
		};
		if (!current())
		{
			for (auto& [id, _] : batch) publish_(id, std::unexpected(Fault::conflict));
			return;
		}
		if (data)
		{
			result.observation = data->observed_at_ms;
			// Without a profile, do not join the histories of unrelated observations.
			result.subject = data->profile && !data->profile->name.empty() ?
			                     content_revision(data->profile->name) :
			                     content_revision(std::format("observation:{}", data->observed_at_ms));
		}
		auto rows = std::make_shared<ResolutionRecords>();
		bool failed_audit = data && !result.revision;
		std::vector<Ticket> tickets;
		for (auto& [ticket, _] : batch) tickets.push_back(ticket);
		diagnostic_pages_.merge(batch);
		writes_.accept([audit = std::move(result), rows](Store& db) { return db.diagnostics(audit, *rows); },
			[this, tickets = std::move(tickets), rows, current, failed_audit,
				epoch = diagnostic_epoch(epoch_, data.get())](Answer saved) mutable
			{
				if (failed_audit)
					rows->issues.push_back({"player_metadata", "source_health", "wfcd-items", "WFCD item catalog",
						"equipment", "Equipment metadata unavailable", "WFCD item catalog", "metadata", "wfcd", "", 1});
				if (writes_.acquisition_fault())
					rows->issues.push_back({"asset_fetch", "source_health", "acquisition_store", "Artwork observations",
						"artwork", "Some acquisition observations were not saved this session", "unknown", "storage",
						"", "", 1});
				Cursor cursor{epoch, content_revision(std::format("{}:{}:{}:{}", rows->revision, rows->stale_ms,
										 failed_audit, writes_.acquisition_fault()))};
				for (auto id : tickets)
				{
					auto request = diagnostic_pages_.extract(id);
					if (!request) continue;
					if (!saved || !current())
					{
						publish_(id, std::unexpected(!saved ? saved.error() : Fault::conflict));
						continue;
					}
					compute::Graph graph;
					auto page = graph.produce([op = std::move(request.mapped()), rows, cursor](compute::Team& team)
						{ return resolution_rows(team, op, cursor, *rows); });
					reads_.submit(id, std::move(graph), page, current);
				}
			});
	}

	void Warframe::diagnostics(Ticket id, ReadDataset op)
	{
		auto data = player_.inventory();
		if (op.expected && op.expected->epoch != diagnostic_epoch(epoch_, data.get()))
			return publish_(id, std::unexpected(Fault::conflict));
		diagnostic_waiters_.emplace(id, std::move(op));
		if (auditing_) return;
		if (!data) return resolution_page({}, {}, diagnostic_generation_);
		bool upgrades = data->upgrades && !data->upgrades->rows.empty();
		if (data->instances && !upgrades)
			for (auto& [_, piece] : data->instances->rows)
			{
				for (auto& config : piece.configs) upgrades |= !config.upgrades.empty();
				if (upgrades) break;
			}
		compute::Graph graph;
		auto equipment = items_.equipment(graph);
		auto mods = upgrades ? items_.mods(graph) : graph.input(ModPin{});
		auto arcanes = upgrades ? items_.arcanes(graph) : graph.input(ModPin{});
		auto output =
			graph.produce([data](compute::Team& team, ItemPin const& catalog, ModPin const& mods, ModPin const& arcanes)
				{ return audit(team, *data, *catalog, mods, arcanes); }, equipment, mods, arcanes);
		auto job = jobs_.submit(std::move(graph), output,
			[this, data, generation = diagnostic_generation_](Result<ResolutionAudit> result)
			{
				auditing_.reset();
				resolution_page(result ? std::move(*result) : ResolutionAudit{}, data, generation);
			});
		if (job) auditing_ = std::move(*job);
		else
			for (auto& [ticket, _] : std::exchange(diagnostic_waiters_, {}))
				publish_(ticket, std::unexpected(Fault::busy));
	}

	void Warframe::records(Ticket id, ReadDataset op)
	{
		bool captures = op.dataset == "captures";
		compute::Graph graph;
		// Take a snapshot in write order. Filtering, sorting and encoding never hold the store.
		auto rows = std::make_shared<HistoryRecords>();
		auto saved = jobs_.reactor<Answer>(graph,
			[this, rows, captures](auto done)
			{
				writes_.accept([rows, captures](Store& db) { return db.records(Game::warframe, captures, *rows); },
					[done = std::move(done)](Answer result) mutable { done(std::move(result)); });
			});
		if (!captures)
		{
			auto page = graph.produce(
				[op = std::move(op), rows, epoch = epoch_](compute::Team& team, Answer const& result) -> Answer
				{
					if (!result) return std::unexpected(result.error());
					return incidents_page(team, op, epoch, *rows);
				},
				saved);
			return reads_.submit(id, std::move(graph), page);
		}
		auto sources = player_.sources();
		auto session = sessions_.read(Game::warframe);
		std::string active;
		if (session.health && session.health->capture) active = session.health->capture->job;
		auto pools = graph.blocking([path = pools_](std::stop_token) { return read_metadata(path); });
		auto page = graph.produce(
			[op = std::move(op), rows, sources, process = session.process, active = std::move(active)](
				compute::Team& team, Answer const& result, PoolReport const& metadata) -> Answer
			{
				if (!result) return std::unexpected(result.error());
				return captures_page(team, op, *rows, sources, metadata, process, active);
			},
			saved, pools);
		reads_.submit(id, std::move(graph), page, [this, revision = rotation_generation_, connected = game_]
			{ return revision == rotation_generation_ && connected == game_; });
	}
} // namespace retinue::service
