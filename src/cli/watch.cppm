module;
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <map>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.cli.watch;
import retinue.cli.terminal;
import retinue.cli.snapshots;
import retinue.tools.search;

namespace retinue::cli
{
	using namespace service;
	using namespace std::chrono_literals;

	namespace
	{
		struct Snapshot
		{
			std::optional<DatasetPage> page;
			std::string error;
		};
		struct Difference
		{
			bool initial{}, recovered{};
			std::vector<std::string> added, removed, changed;
			DatasetPage previous{};
		};

		// A watch can span more requests than there are simultaneous RPCs.
		// Validate the whole sample before touching any previous-good rows.
		std::string_view feed(std::string_view dataset)
		{
			return dataset == "trader-items" || dataset == "teshin" ? dataset : "world";
		}

		struct Observation
		{
			Cursor edition{};
			std::map<std::string_view, Cursor> projections;
			bool changed{};

			void include(std::string_view name, DatasetPage const& page)
			{
				Cursor source{page.cursor.epoch, page.world_revision};
				if (!edition.epoch) edition = source;
				auto [row, _] = projections.try_emplace(name, page.cursor);
				changed |= !source.revision || source != edition || row->second != page.cursor;
			}
		};

		Result<std::vector<tools::SearchResult>> sample(std::string const& path, std::vector<ReadDataset>& requests)
		{
			using namespace std::chrono;
			auto until = tools::Clock::now() + 35s;
			for (unsigned attempt = 0;; ++attempt)
			{
				auto at = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
				for (auto& request : requests) request.as_of_ms = at;
				auto search = tools::Search::batch(path, requests, until, tools::Audience::terminal);
				if (!search) return std::unexpected(search.error());
				if (auto ok = search->wait(); !ok) return std::unexpected(ok.error());
				auto results = std::move(*search).results();
				std::map<std::string_view, Observation> reads;
				for (auto& result : results)
					if (result.page) reads[feed(result.name)].include(result.name, *result.page);
				if (!attempt && std::ranges::any_of(reads, [](auto& entry) { return entry.second.changed; })) continue;
				for (auto& result : results)
					if (result.page && reads[feed(result.name)].changed)
					{
						result.page.reset();
						result.error = "source changed during watch sample";
					}
				return results;
			}
		}

		// A failed or truncated page must never become a baseline. This also
		// makes the first successful read after a gap compare to the last good one.
		std::optional<Difference> update(Snapshot& state, tools::SearchResult&& result, bool always)
		{
			auto failure = [&](std::string reason) -> std::optional<Difference>
			{
				if (!always && reason == state.error) return {};
				state.error = std::move(reason);
				return Difference{};
			};
			if (!result.page) return failure(std::move(result.error));
			auto& current = *result.page;
			if (current.stale_observed_ms) return failure("provider unavailable; only stale data available");
			if (current.total != current.rows.size()) return failure("more than 5000 matches; narrow the filter");
			if (state.page && state.page->fields != current.fields) return failure("changed dataset schema");
			auto col = std::ranges::find(current.fields, "id") - current.fields.begin();
			std::map<std::string_view, std::size_t> indices;
			for (std::size_t i = 0; i < current.rows.size(); ++i)
			{
				auto& row = current.rows[i];
				auto* id = std::size_t(col) < row.size() ? std::get_if<std::string>(&row[col]) : nullptr;
				if (!id || id->empty() || !indices.try_emplace(*id, i).second)
					return failure("missing or duplicate row identity");
			}
			Difference diff;
			diff.initial = !state.page;
			diff.recovered = !state.error.empty();
			state.error.clear();
			if (state.page)
			{
				diff.previous.fields = current.fields;
				for (auto& old : state.page->rows)
				{
					auto& key = std::get<std::string>(old[col]);
					auto it = indices.find(key);
					if (it == indices.end()) diff.removed.push_back(key);
					else
					{
						bool same = current.rows[it->second] == old;
						indices.erase(it);
						if (same) continue;
						diff.changed.push_back(key);
					}
					diff.previous.rows.push_back(std::move(old));
				}
				diff.previous.total = diff.previous.rows.size();
			}
			for (auto& row : current.rows)
			{
				auto& key = std::get<std::string>(row[col]);
				if (indices.contains(key)) diff.added.push_back(key);
			}
			state.page = std::move(current);
			if (!diff.initial && !diff.recovered && !always && diff.added.empty() && diff.previous.rows.empty())
				return {};
			return diff;
		}

		void write(
			json::Object out, unsigned position, ReadDataset const& spec, Snapshot const& state, Difference const& diff)
		{
			out.number("index", position);
			out.text("dataset", spec.dataset);
			out.text("filter", spec.filter);
			if (!state.error.empty()) return out.text("error", state.error);
			out.flag("initial", diff.initial);
			out.flag("recovered", diff.recovered);
			auto ids = [&](char const* name, auto const& values)
			{
				auto* list = out.array(name);
				for (auto& id : values) yyjson_mut_arr_add_strncpy(out.doc(), list, id.data(), id.size());
			};
			ids("added", diff.added);
			ids("removed", diff.removed);
			ids("changed", diff.changed);
			if (diff.previous.total) tools::write_rows(out.object("previous"), diff.previous);
			tools::write(out, *state.page);
		}

		void display(unsigned position, ReadDataset const& spec, Snapshot const& state, Difference const& diff)
		{
			std::printf("[%u] %s", position, spec.dataset.c_str());
			if (!spec.filter.empty()) std::printf(" (%s)", spec.filter.c_str());
			if (!state.error.empty())
			{
				std::printf(": %s\n", state.error.c_str());
				return;
			}
			if (diff.recovered) std::printf(" (recovered)");
			if (!diff.initial)
				std::printf(": %zu added, %zu changed, %zu removed", diff.added.size(), diff.changed.size(),
					diff.removed.size());
			std::puts("");
			if (diff.previous.total)
			{
				std::puts("Previous:");
				print(diff.previous);
				std::puts("Current:");
			}
			if (!state.page->total) std::puts("No matches");
			else print(*state.page);
		}
	} // namespace

	export Result<int> watch_world(std::string const& path, bool machine, std::vector<std::string> const& names,
		std::string_view fields, std::string_view order, unsigned interval, bool once, bool always,
		tools::SnapshotFiles const& files, std::string const& language)
	{
		if (interval < 1 || interval > 86400) return fail(Errc::invalid, "interval must be 1 to 86400 seconds");
		if (names.empty() || names.size() > 32) return fail(Errc::invalid, "expected 1 to 32 world queries");
		std::vector<ReadDataset> requests;
		for (auto& name : names)
		{
			auto colon = name.find(':');
			auto& op = requests.emplace_back();
			op.dataset = name.substr(0, colon);
			auto* schema = query::dataset(op.dataset);
			if (!schema || schema->source != query::Source::world || !schema->field("id"))
				return fail(Errc::invalid, "expected a world dataset");
			if (colon != name.npos) op.filter = name.substr(colon + 1);
			if (op.filter.size() > 2048 || !schema->order(order, false))
				return fail(Errc::invalid, "invalid filter length or ordering");
			op.order = order;
			op.limit = 5000;
			if (fields.empty())
			{
				for (auto& f : schema->fields)
					if (f.selected) op.fields.emplace_back(f.name);
				if (op.dataset == "world") op.fields.emplace_back("data");
			}
			else
			{
				auto rest = fields;
				for (;;)
				{
					auto comma = rest.find(',');
					auto key = rest.substr(0, comma);
					if ((!schema->field(key) && !schema->path(key)) || std::ranges::contains(op.fields, key))
						return fail(Errc::invalid, "unknown or duplicate field");
					op.fields.emplace_back(key);
					if (comma == rest.npos) break;
					rest.remove_prefix(comma + 1);
				}
			}
			if (!std::ranges::contains(op.fields, "id")) op.fields.insert(op.fields.begin(), "id");
			if (op.fields.size() > 32) return fail(Errc::invalid, "select at most 32 fields including id");
		}

		if (auto ok = tools::select_language(requests, language); !ok) return std::unexpected(ok.error());
		if (auto ok = files.bind(requests); !ok) return std::unexpected(ok.error());
		std::vector<Snapshot> states(requests.size());
		SnapshotRefresh refresh;
		for (;;)
		{
			refresh.due(path, files);
			auto tick = sample(path, requests);
			if (!tick) return std::unexpected(tick.error());
			auto& results = *tick;
			json::Document doc;
			json::Object root(doc, doc.root);
			auto* list = root.array("specs");
			bool failed = false, emitted = false;
			for (unsigned i = 0; i < results.size(); ++i)
			{
				auto diff = update(states[i], std::move(results[i]), always);
				failed |= !states[i].error.empty();
				if (!diff) continue;
				emitted = true;
				if (machine) write(root.add(list), i, requests[i], states[i], *diff);
				else display(i, requests[i], states[i], *diff);
			}
			if (machine && emitted)
			{
				using namespace std::chrono;
				root.number(
					"timestamp_ms", duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
				auto encoded = doc.encode();
				if (!encoded) return std::unexpected(encoded.error());
				if (std::puts(encoded->c_str()) < 0) return 1;
			}
			if (std::fflush(stdout)) return 1;
			if (once) return failed ? 1 : 0;
			// No held server credit while sleeping. A closed pipe also stops a
			// quiet watch, even when no further rows would be printed.
			pollfd sink{STDOUT_FILENO, 0, 0};
			int status = poll(&sink, 1, int(interval * 1000));
			if (status > 0) return 0;
			if (status < 0 && errno != EINTR) return fail(Errc::io, "waiting for next query");
		}
	}
} // namespace retinue::cli
