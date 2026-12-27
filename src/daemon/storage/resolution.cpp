module;
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <sqlite3.h>

module retinue.daemon.storage.store;

namespace retinue::service
{
	namespace
	{
		std::int64_t observed_ms()
		{
			using namespace std::chrono;
			return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		}

		// Inside a single writer transaction mark the old projection, revive
		// matching identities and remove only those not observed in this scope.
		bool replace(sqlite3* db, std::string const& owner, std::vector<ResolutionIssue> const& rows, std::int64_t now)
		{
			auto apply = [&](char const* sql)
			{
				auto stmt = prepare(db, sql);
				return stmt && bind(stmt.get(), 1, owner) && sqlite3_step(stmt.get()) == SQLITE_DONE;
			};
			if (rows.empty()) return apply("DELETE FROM resolution_issue WHERE owner=?");
			if (!apply("UPDATE resolution_issue SET last=0 WHERE owner=?")) return false;
			auto upsert = prepare(db, R"sql(
				INSERT INTO resolution_issue VALUES(?,?,?,?,?,?,?,?,?,?,?,1,?12,?12)
				ON CONFLICT(owner,scope,kind,identity) DO UPDATE SET
					name=excluded.name, collection=excluded.collection, reason=excluded.reason,
					fallback=excluded.fallback, category=excluded.category, attempts=excluded.attempts,
					catalog=excluded.catalog, last=excluded.last, count=resolution_issue.count+1
				WHERE resolution_issue.last=0
			)sql");
			auto* s = upsert.get();
			if (!s || !bind(s, 1, owner) || sqlite3_bind_int64(s, 12, now)) return false;
			for (auto& row : rows)
			{
				if (row.kind.empty() || row.identity.empty() || row.scope.empty() || !bind(s, 2, row.scope) ||
					!bind(s, 3, row.kind) || !bind(s, 4, row.identity) || !bind(s, 5, row.name) ||
					!bind(s, 6, row.collection) || !bind(s, 7, row.reason) || !bind(s, 8, row.fallback) ||
					!bind(s, 9, row.category) || !bind(s, 10, row.attempts) || !bind(s, 11, row.catalog) ||
					sqlite3_step(s) != SQLITE_DONE || sqlite3_reset(s))
					return false;
			}
			return apply("DELETE FROM resolution_issue WHERE owner=? AND last=0");
		}
	} // namespace

	Answer Store::artwork(std::vector<ResolutionIssue> const& issues)
	{
		auto* db = db_->handle;
		if (!run(db, "BEGIN")) return failed;
		Transaction guard{db};
		auto erase = prepare(db, "DELETE FROM resolution_issue WHERE owner=?");
		auto now = observed_ms();
		bool changed = false;
		for (auto& row : issues)
		{
			auto owner = row.scope + ":" + row.identity;
			if (row.reason.empty())
			{
				if (!erase || !bind(erase.get(), 1, owner) || sqlite3_step(erase.get()) != SQLITE_DONE ||
					sqlite3_reset(erase.get()))
					return failed;
				changed |= sqlite3_changes(db) != 0;
			}
			else
			{
				if (!replace(db, owner, {row}, now)) return failed;
				changed = true;
			}
		}
		if (!run(db, "COMMIT")) return failed;
		if (changed) ++db_->resolution_revision;
		return Receipt{};
	}

	Answer Store::diagnostics(ResolutionAudit const& audit, ResolutionRecords& out)
	{
		auto* db = db_->handle;
		bool include_player = false;
		if (audit.observation)
		{
			auto prior =
				prepare(db, "SELECT observation,revision,observed_ms,subject FROM resolution_audit WHERE singleton=1");
			if (!prior) return failed;
			int rc = sqlite3_step(prior.get());
			if (rc != SQLITE_DONE && rc != SQLITE_ROW) return failed;
			bool same_subject =
				rc == SQLITE_ROW && std::uint64_t(sqlite3_column_int64(prior.get(), 3)) == audit.subject;
			bool same = same_subject && std::uint64_t(sqlite3_column_int64(prior.get(), 0)) == audit.observation;
			bool current = same && std::uint64_t(sqlite3_column_int64(prior.get(), 1)) == audit.revision;
			if (same && !audit.revision) out.stale_ms = sqlite3_column_int64(prior.get(), 2);
			prior.reset();
			// A page continuation or repeated lookup is not a new observation.
			// A failed audit has no revision and must not replace the prior set.
			if (audit.revision && !current)
			{
				auto stamp = observed_ms();
				if (!run(db, "BEGIN")) return failed;
				Transaction guard{db};
				if (!same_subject && !run(db, "DELETE FROM resolution_issue WHERE owner='player'")) return failed;
				auto save = prepare(db, "INSERT OR REPLACE INTO resolution_audit VALUES(1,?,?,?,?)");
				if (!save || sqlite3_bind_int64(save.get(), 1, sqlite3_int64(audit.observation)) ||
					sqlite3_bind_int64(save.get(), 2, sqlite3_int64(audit.revision)) ||
					sqlite3_bind_int64(save.get(), 3, stamp) ||
					sqlite3_bind_int64(save.get(), 4, sqlite3_int64(audit.subject)) ||
					sqlite3_step(save.get()) != SQLITE_DONE || !replace(db, "player", audit.issues, stamp) ||
					!run(db, "COMMIT"))
					return failed;
				++db_->resolution_revision;
			}
			include_player = same || audit.revision;
		}
		out.revision = db_->resolution_revision;
		auto rows = prepare(db, R"sql(
			SELECT scope,kind,identity,name,collection,reason,fallback,category,attempts,catalog,count,first,last
			FROM resolution_issue WHERE ? OR owner<>'player' ORDER BY kind,identity,scope
		)sql");
		auto* s = rows.get();
		if (!s || sqlite3_bind_int(s, 1, include_player)) return failed;
		int status;
		while ((status = sqlite3_step(s)) == SQLITE_ROW)
		{
			auto& row = out.issues.emplace_back();
			int i = 0;
			for (auto* value : {&row.scope, &row.kind, &row.identity, &row.name, &row.collection, &row.reason,
					 &row.fallback, &row.category, &row.attempts, &row.catalog})
			{
				auto* text = reinterpret_cast<char const*>(sqlite3_column_text(s, i));
				int size = sqlite3_column_bytes(s, i++);
				if (!text || size > 4096) return failed;
				value->assign(text, size);
			}
			row.count = sqlite3_column_int64(s, 10);
			row.first = sqlite3_column_int64(s, 11);
			row.last = sqlite3_column_int64(s, 12);
		}
		if (status != SQLITE_DONE) return failed;
		return Receipt{};
	}
} // namespace retinue::service
