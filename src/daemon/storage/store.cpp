module;
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <sqlite3.h>

module retinue.daemon.storage.store;
import retinue.daemon.products;
import retinue.daemon.storage.history;

namespace retinue::service
{
	// Bump independently of the database version when solver semantics or result encoding change.
	static constexpr int plan_schema = 1;

	Store::Database::~Database()
	{
		if (handle) sqlite3_close(handle);
	}
	Transaction::~Transaction()
	{
		if (!sqlite3_get_autocommit(db)) run(db, "ROLLBACK");
	}

	Statement prepare(sqlite3* db, char const* sql)
	{
		sqlite3_stmt* stmt{};
		sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
		return Statement(stmt, sqlite3_finalize);
	}
	bool run(sqlite3* db, char const* sql)
	{
		return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
	}
	bool bind(sqlite3_stmt* stmt, int position, std::string const& value)
	{
		return sqlite3_bind_text(stmt, position, value.data(), int(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
	}

	std::optional<std::int64_t> issued(std::string_view id)
	{
		auto end = id.find(':');
		if (end == std::string_view::npos || id.size() - end != 33) return {};
		std::int64_t seconds{};
		auto [pos, error] = std::from_chars(id.data(), id.data() + end, seconds);
		if (error != std::errc{} || pos != id.data() + end) return {};
		if (!std::ranges::all_of(
				id.substr(end + 1), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
			return {};
		return seconds;
	}
	Store::Store(std::unique_ptr<Database> db) : db_(std::move(db)) {}
	Store::~Store() = default;

	Result<std::unique_ptr<Store>> Store::open(std::string const& path, Access mode)
	{
		return open(path, mode, nullptr);
	}

	Result<std::unique_ptr<Store>> Store::open(std::string const& path, Access mode, Initial const* initial)
	{
		auto owner = std::make_unique<Database>();
		auto& db = owner->handle;
		bool probe = mode == Access::probe;
		int access = probe ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
		if (int code = sqlite3_open_v2(path.c_str(), &db, access | SQLITE_OPEN_NOFOLLOW, nullptr); code)
			return fail(Errc::io, "open service database", code);
		sqlite3_busy_timeout(db, 1000);
		int version{};
		{
			auto query = prepare(db, "PRAGMA user_version");
			if (!query || sqlite3_step(query.get()) != SQLITE_ROW)
				return fail(Errc::io, "read service database version");
			version = sqlite3_column_int(query.get(), 0);
		}
		if (initial ? (probe || version != 0) : (version < 2 || version > service_schema))
			return fail(Errc::invalid, "incompatible service database");
		if (!probe && !run(db, "PRAGMA synchronous=FULL")) return fail(Errc::io, "configure service database");

		// A writer publishes only the complete schema and its initial data. A later
		// migration or validation failure must leave the old generation usable.
		bool upgrade = !probe && version != service_schema;
		if (upgrade && !run(db, "BEGIN IMMEDIATE")) return fail(Errc::io, "begin service database upgrade");
		Transaction guard{db};
		if (initial)
		{
			if (!run(db, R"sql(
            CREATE TABLE notification_policy(
                singleton INTEGER PRIMARY KEY CHECK(singleton=1),
                revision INTEGER NOT NULL CHECK(revision>=0),
                mode INTEGER NOT NULL CHECK(mode BETWEEN 0 AND 2)
            ) STRICT;
            CREATE TABLE notification_filter(
                position INTEGER PRIMARY KEY, location TEXT NOT NULL, mode TEXT NOT NULL,
                steel_path TEXT NOT NULL, type TEXT NOT NULL
            ) STRICT;
            CREATE TABLE notification_receipt(
                identity TEXT PRIMARY KEY, issued INTEGER NOT NULL,
                precondition TEXT NOT NULL, mode INTEGER NOT NULL, revision INTEGER NOT NULL
            ) STRICT, WITHOUT ROWID;
            CREATE INDEX notification_retirement ON notification_receipt(issued);
            CREATE TABLE build_group(
                id TEXT PRIMARY KEY, revision INTEGER NOT NULL CHECK(revision>0),
                document TEXT NOT NULL
            ) STRICT, WITHOUT ROWID;
            PRAGMA user_version=2;
        )sql"))
				return fail(Errc::io, "initialize service database");
			version = 2;
		}
		if (!prepare(db, "SELECT id,revision,document FROM build_group LIMIT 0"))
			return fail(Errc::invalid, "incompatible build store");
		if (!prepare(db, "SELECT identity,issued,precondition,mode,revision FROM notification_receipt LIMIT 0"))
			return fail(Errc::invalid, "incompatible receipt store");
		// v2 filters were immutable, so every surviving receipt names the same
		// filter version. A candidate generation may probe but never upgrade it.
		if (!probe && version == 2)
		{
			if (!run(db, R"sql(
            ALTER TABLE notification_receipt ADD COLUMN changed_filters INTEGER NOT NULL DEFAULT 0;
            ALTER TABLE notification_filter RENAME TO initial_filter;
            CREATE TABLE notification_filter(
                since INTEGER NOT NULL, position INTEGER NOT NULL,
                location TEXT NOT NULL, mode TEXT NOT NULL, steel_path TEXT NOT NULL, type TEXT NOT NULL,
                PRIMARY KEY(since,position)
            ) STRICT, WITHOUT ROWID;
            INSERT INTO notification_filter SELECT 0,position,location,mode,steel_path,type FROM initial_filter;
            DROP TABLE initial_filter;
            CREATE TABLE incidents(
                game INTEGER NOT NULL, name TEXT NOT NULL, build TEXT NOT NULL, detail TEXT NOT NULL,
                first INTEGER NOT NULL, last INTEGER NOT NULL, count INTEGER NOT NULL,
                PRIMARY KEY(game,name)
            ) STRICT, WITHOUT ROWID;
            CREATE TABLE build_receipt(
                identity TEXT PRIMARY KEY, issued INTEGER NOT NULL, intent BLOB NOT NULL
            ) STRICT, WITHOUT ROWID;
            CREATE INDEX build_retirement ON build_receipt(issued);
            CREATE TABLE retired_group(id TEXT PRIMARY KEY) STRICT, WITHOUT ROWID;
            PRAGMA user_version=3;
        )sql"))
				return fail(Errc::io, "upgrade notification history");
			version = 3;
		}
		if (version >= 3 && (!prepare(db, "SELECT game,name,build,detail,first,last,count FROM incidents LIMIT 0") ||
								!prepare(db, "SELECT identity,issued,intent FROM build_receipt LIMIT 0") ||
								!prepare(db, "SELECT id FROM retired_group LIMIT 0") ||
								!prepare(db, "SELECT since FROM notification_filter LIMIT 0") ||
								!prepare(db, "SELECT changed_filters FROM notification_receipt LIMIT 0")))
			return fail(Errc::invalid, "incompatible policy history");
		if (!probe && version == 3)
		{
			if (!run(db, R"sql(
            CREATE TABLE remote_effect(
                scope TEXT NOT NULL, identity TEXT NOT NULL, issued INTEGER NOT NULL,
                intent TEXT NOT NULL, desired TEXT NOT NULL,
                state INTEGER NOT NULL CHECK(state BETWEEN 0 AND 4),
                PRIMARY KEY(scope,identity)
            ) STRICT, WITHOUT ROWID;
            CREATE UNIQUE INDEX unresolved_effect ON remote_effect(scope) WHERE state=0;
            CREATE INDEX effect_retirement ON remote_effect(issued) WHERE state<>0;
            PRAGMA user_version=4;
        )sql"))
				return fail(Errc::io, "upgrade remote effects");
			version = 4;
		}
		if (version >= 4 &&
			!prepare(db, "SELECT scope,identity,issued,intent,desired,state FROM remote_effect LIMIT 0"))
			return fail(Errc::invalid, "incompatible effect store");
		if (!probe && version == 4)
		{
			if (!run(db, R"sql(
            CREATE TABLE resolved_incident(
                id INTEGER PRIMARY KEY, game INTEGER NOT NULL, name TEXT NOT NULL, build TEXT NOT NULL,
                detail TEXT NOT NULL, first INTEGER NOT NULL, last INTEGER NOT NULL,
                count INTEGER NOT NULL, resolved INTEGER NOT NULL
            ) STRICT;
            CREATE INDEX resolved_by_game ON resolved_incident(game,id);
            CREATE TABLE capture_observation(
                game INTEGER NOT NULL, result INTEGER NOT NULL, updated_ms INTEGER NOT NULL,
                job TEXT NOT NULL, state TEXT NOT NULL, directory TEXT NOT NULL, error TEXT NOT NULL,
                elapsed_ms INTEGER NOT NULL, read_bytes INTEGER NOT NULL, written_bytes INTEGER NOT NULL,
                PRIMARY KEY(game,result)
            ) STRICT, WITHOUT ROWID;
            PRAGMA user_version=5;
        )sql"))
				return fail(Errc::io, "upgrade diagnostic history");
			version = 5;
		}
		if (version >= 5 &&
			(!prepare(
				 db, "SELECT id,game,name,build,detail,first,last,count,resolved FROM resolved_incident LIMIT 0") ||
				!prepare(db,
					"SELECT game,result,updated_ms,job,state,directory,error,elapsed_ms,read_bytes,written_bytes FROM capture_observation LIMIT 0")))
			return fail(Errc::invalid, "incompatible diagnostic history");
		if (!probe && version == 5)
		{
			if (!run(db, R"sql(
            CREATE TABLE resolution_issue(
                owner TEXT NOT NULL, scope TEXT NOT NULL, kind TEXT NOT NULL, identity TEXT NOT NULL,
                name TEXT NOT NULL, collection TEXT NOT NULL, reason TEXT NOT NULL, fallback TEXT NOT NULL,
                category TEXT NOT NULL, attempts TEXT NOT NULL, catalog TEXT NOT NULL,
                count INTEGER NOT NULL, first INTEGER NOT NULL, last INTEGER NOT NULL,
                PRIMARY KEY(owner,scope,kind,identity)
            ) STRICT, WITHOUT ROWID;
            CREATE TABLE resolution_audit(
                singleton INTEGER PRIMARY KEY CHECK(singleton=1), observation INTEGER NOT NULL,
                revision INTEGER NOT NULL, observed_ms INTEGER NOT NULL, subject INTEGER NOT NULL
            ) STRICT;
            PRAGMA user_version=6;
        )sql"))
				return fail(Errc::io, "upgrade resolution observations");
			version = 6;
		}
		if (version >= 6 &&
			(!prepare(db,
				 "SELECT owner,scope,kind,identity,name,collection,reason,fallback,category,attempts,catalog,count,first,last FROM resolution_issue LIMIT 0") ||
				!prepare(
					db, "SELECT observation,revision,observed_ms,subject FROM resolution_audit WHERE singleton=1")))
			return fail(Errc::invalid, "incompatible resolution observations");
		if (!probe && version == 6)
		{
			if (!run(db, R"sql(
            ALTER TABLE capture_observation ADD COLUMN expires_ms INTEGER NOT NULL DEFAULT 0;
            PRAGMA user_version=7;
        )sql"))
				return fail(Errc::io, "upgrade capture deadlines");
			version = 7;
		}
		if (version >= 7 && !prepare(db, "SELECT expires_ms FROM capture_observation LIMIT 0"))
			return fail(Errc::invalid, "incompatible capture deadlines");
		if (!probe && version == 7)
		{
			if (!run(db, R"sql(
            CREATE TABLE IF NOT EXISTS build_plan(
                stamp INTEGER PRIMARY KEY AUTOINCREMENT,
                id TEXT NOT NULL UNIQUE, revision INTEGER NOT NULL, schema INTEGER NOT NULL,
                equipment INTEGER NOT NULL, mods INTEGER NOT NULL, copy INTEGER NOT NULL, instance TEXT NOT NULL,
                digest INTEGER NOT NULL DEFAULT 0, proof INTEGER NOT NULL DEFAULT 0, result BLOB NOT NULL DEFAULT X''
            ) STRICT;
            PRAGMA user_version=8;
        )sql"))
				return fail(Errc::io, "upgrade build plans");
			version = 8;
		}
		if (version >= 8 &&
			!prepare(db,
				"SELECT stamp,id,revision,schema,equipment,mods,copy,instance,digest,proof,result FROM build_plan LIMIT 0"))
			return fail(Errc::invalid, "incompatible build plans");
		if (!probe && version == 8)
		{
			// Older receipts always advanced the precondition by one. Repeating
			// a snapshot can now succeed without publishing a group revision.
			if ((!prepare(db, "SELECT revision FROM build_receipt LIMIT 0") &&
					!run(db, "ALTER TABLE build_receipt ADD COLUMN revision INTEGER CHECK(revision>0)")) ||
				!run(db, "PRAGMA user_version=9"))
				return fail(Errc::io, "upgrade build receipts");
			version = 9;
		}
		if (version >= 9 && !prepare(db, "SELECT revision FROM build_receipt LIMIT 0"))
			return fail(Errc::invalid, "incompatible build receipts");
		if (!probe && version == 9)
		{
			// Keep the previous explanation, not another copy of every repeated
			// failure. Bind it to the archive row before the name can reopen.
			if (!run(db, R"sql(
            CREATE TABLE IF NOT EXISTS incident_change(
                id INTEGER PRIMARY KEY, game INTEGER NOT NULL, name TEXT NOT NULL,
                build TEXT NOT NULL, detail TEXT NOT NULL, last INTEGER NOT NULL,
                report INTEGER NOT NULL, episode INTEGER
            ) STRICT;
            CREATE INDEX IF NOT EXISTS changes_by_game ON incident_change(game,id);
            CREATE INDEX IF NOT EXISTS changes_by_episode ON incident_change(episode,game,name);
            CREATE TRIGGER IF NOT EXISTS incident_changed AFTER UPDATE ON incidents
            WHEN OLD.detail != NEW.detail OR OLD.build != NEW.build BEGIN
                INSERT INTO incident_change(game,name,build,detail,last,report)
                    VALUES(OLD.game,OLD.name,OLD.build,OLD.detail,OLD.last,OLD.count);
                DELETE FROM incident_change WHERE game=NEW.game AND id <=
                    (SELECT id FROM incident_change WHERE game=NEW.game ORDER BY id DESC LIMIT 1 OFFSET 512);
            END;
            CREATE TRIGGER IF NOT EXISTS incident_closed AFTER INSERT ON resolved_incident BEGIN
                UPDATE incident_change SET episode=NEW.id
                    WHERE episode IS NULL AND game=NEW.game AND name=NEW.name;
            END;
            CREATE TRIGGER IF NOT EXISTS incident_retired AFTER DELETE ON resolved_incident BEGIN
                DELETE FROM incident_change WHERE episode=OLD.id;
            END;
            PRAGMA user_version=10;
        )sql"))
				return fail(Errc::io, "upgrade incident evidence");
			version = 10;
		}
		if (version >= 10 &&
			!prepare(db, "SELECT game,name,build,detail,last,report,episode FROM incident_change LIMIT 0"))
			return fail(Errc::invalid, "incompatible incident evidence");
		if (initial)
		{
			if (auto ok = seed(db, initial->policy, initial->groups); !ok) return std::unexpected(ok.error());
		}
		if (upgrade && !run(db, "COMMIT")) return fail(Errc::io, "commit service database upgrade");
		owner->version = version;
		return std::unique_ptr<Store>(new Store(std::move(owner)));
	}

	Outcome Store::load(std::uint64_t epoch) const
	{
		auto query = prepare(db_->handle, "SELECT revision,mode FROM notification_policy WHERE singleton=1");
		if (!query || sqlite3_step(query.get()) != SQLITE_ROW) return failed;
		auto revision = sqlite3_column_int64(query.get(), 0);
		auto mode = sqlite3_column_int(query.get(), 1);
		if (revision < 0 || mode < 0 || mode > 2) return failed;
		return read_filters({{epoch, std::uint64_t(revision)}, Mode(mode), {}});
	}

	Outcome Store::read_filters(Notifications state) const
	{
		auto rows = prepare(db_->handle,
			db_->version == 2 ?
				"SELECT location,mode,steel_path,type FROM notification_filter ORDER BY position" :
				"SELECT location,mode,steel_path,type FROM notification_filter "
				"WHERE since=(SELECT max(since) FROM notification_filter WHERE since<=?) ORDER BY position");
		if (!rows || (db_->version != 2 && sqlite3_bind_int64(rows.get(), 1, state.cursor.revision))) return failed;
		int rc{};
		while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW)
		{
			if (state.filters.size() >= max_filters) return failed;
			auto field = [&](int i)
			{
				return reinterpret_cast<char const*>(sqlite3_column_text(rows.get(), i));
			};
			for (int i = 0; i < 4; ++i)
			{
				auto text = field(i);
				auto size = unsigned(sqlite3_column_bytes(rows.get(), i));
				if (!text || size > max_field || std::string_view(text, size).contains('\0')) return failed;
			}
			state.filters.push_back({field(0), field(1), field(2), field(3)});
		}
		if (rc != SQLITE_DONE || state.filters.empty()) return failed;
		return state;
	}

	static bool save_filters(sqlite3* db, Notifications const& policy)
	{
		auto insert = prepare(db, "INSERT INTO notification_filter VALUES(?,?,?,?,?,?)");
		int index{};
		for (auto& row : policy.filters)
		{
			if (!insert || sqlite3_reset(insert.get()) || sqlite3_bind_int64(insert.get(), 1, policy.cursor.revision) ||
				sqlite3_bind_int(insert.get(), 2, index++) || !bind(insert.get(), 3, row.location) ||
				!bind(insert.get(), 4, row.mode) || !bind(insert.get(), 5, row.steel_path) ||
				!bind(insert.get(), 6, row.type) || sqlite3_step(insert.get()) != SQLITE_DONE)
				return false;
		}
		return true;
	}

	Status Store::seed(sqlite3* db, Notifications const& policy, Groups const& groups)
	{
		auto initial = prepare(db, "INSERT INTO notification_policy VALUES(1,?,?)");
		if (!initial || sqlite3_bind_int64(initial.get(), 1, policy.cursor.revision) ||
			sqlite3_bind_int(initial.get(), 2, int(policy.mode)) || sqlite3_step(initial.get()) != SQLITE_DONE)
			return fail(Errc::io, "initialize notification settings");
		if (!save_filters(db, policy)) return fail(Errc::io, "import notification filter");
		auto save = prepare(db, "INSERT INTO build_group(id,revision,document) VALUES(?,?,?)");
		for (auto const& [id, group] : groups)
		{
			if (!save || sqlite3_reset(save.get()) || !bind(save.get(), 1, id) ||
				sqlite3_bind_int64(save.get(), 2, group.revision) || !bind(save.get(), 3, group.document) ||
				sqlite3_step(save.get()) != SQLITE_DONE)
				return fail(Errc::io, "import build group");
		}
		return {};
	}

	Status Store::verify_groups(Groups const& groups) const
	{
		auto query = prepare(db_->handle, "SELECT id,revision,document FROM build_group ORDER BY id");
		if (!query) return fail(Errc::io, "read imported builds");
		for (auto const& [id, group] : groups)
		{
			auto equal = [&](int column, std::string const& expected)
			{
				auto* text = reinterpret_cast<char const*>(sqlite3_column_text(query.get(), column));
				return text && std::string_view(text, sqlite3_column_bytes(query.get(), column)) == expected;
			};
			if (sqlite3_step(query.get()) != SQLITE_ROW || !equal(0, id) ||
				sqlite3_column_int64(query.get(), 1) != group.revision || !equal(2, group.document))
				return fail(Errc::invalid, "verify imported build group");
		}
		if (sqlite3_step(query.get()) != SQLITE_DONE) return fail(Errc::invalid, "verify imported build count");
		return {};
	}

	Answer Store::groups(ReadBuilds const& read) const
	{
		auto sql = std::format(R"sql(
        SELECT id,revision,json_extract(document,'$.name'),json_extract(document,'$.definition_id'),
               json_array_length(document,'$.members'),CASE WHEN ?1<>'' THEN document ELSE '' END,{}
        FROM build_group AS g WHERE (?1='' AND id>?2) OR id=?1 ORDER BY id LIMIT 129
    )sql",
			db_->version >= 8 ?
				"(SELECT stamp FROM build_plan WHERE id=g.id AND revision=g.revision AND schema=?3 AND stamp>0)" :
				"0");
		auto query = prepare(db_->handle, sql.c_str());
		if (!query || !bind(query.get(), 1, read.id) || !bind(query.get(), 2, read.after) ||
			(db_->version >= 8 && sqlite3_bind_int(query.get(), 3, plan_schema)))
			return failed;
		Builds result;
		int rc{};
		auto text = [&](int i)
		{
			return reinterpret_cast<char const*>(sqlite3_column_text(query.get(), i));
		};
		std::size_t bytes = 0;
		while ((rc = sqlite3_step(query.get())) == SQLITE_ROW)
		{
			if (!text(0) || !text(2) || !text(3) || !text(5)) return failed;
			bytes += 80;
			for (int i : {0, 2, 3, 5}) bytes += sqlite3_column_bytes(query.get(), i);
			if (bytes > max_reply - 128 || result.groups.size() == 128)
			{
				if (result.groups.empty()) return failed;
				result.next = result.groups.back().id;
				return result;
			}
			result.groups.emplace_back(text(0), sqlite3_column_int64(query.get(), 1), text(2), text(3),
				sqlite3_column_int(query.get(), 4), text(5), sqlite3_column_int64(query.get(), 6));
		}
		if (rc != SQLITE_DONE) return failed;
		return result;
	}

	Answer Store::current(BuildReceipt const& key) const
	{
		auto query = prepare(db_->handle, "SELECT 1 FROM build_group WHERE id=? AND revision=?");
		if (!query || !bind(query.get(), 1, key.id) || sqlite3_bind_int64(query.get(), 2, key.revision)) return failed;
		switch (sqlite3_step(query.get()))
		{
		case SQLITE_ROW: return key;
		case SQLITE_DONE: return std::unexpected(Fault::conflict);
		default: return failed;
		}
	}

	namespace
	{
		constexpr std::string_view proof_columns = R"sql(
			p.stamp,CASE WHEN octet_length(p.id)<=256 THEN p.id END,p.revision,p.schema,
			p.equipment,p.mods,p.copy,CASE WHEN octet_length(p.instance)<=256 THEN p.instance END,p.digest,p.proof
		)sql";

		// Keep the proof independently verifiable: retirement never loads the result.
		std::uint64_t plan_proof(std::string_view id, std::uint64_t revision, std::uint64_t stamp,
			PlanEvidence const& evidence, std::uint64_t digest)
		{
			return content_revision(std::format("{}:{}:{}:{}:{}:{}:{}:{}:{}:{}", plan_schema, revision, stamp,
				evidence.equipment, evidence.mods, evidence.copy, digest, id.size(), id, evidence.instance));
		}

		std::optional<PlanEvidence> read_proof(sqlite3_stmt* row)
		{
			auto stamp = sqlite3_column_int64(row, 0);
			auto revision = sqlite3_column_int64(row, 2);
			if (stamp <= 0 || revision <= 0 || sqlite3_column_int64(row, 3) != plan_schema) return {};
			auto text = [row](int column) -> std::optional<std::string_view>
			{
				auto* data = reinterpret_cast<char const*>(sqlite3_column_text(row, column));
				int size = sqlite3_column_bytes(row, column);
				if (!data || size > 256) return {};
				std::string_view value(data, size);
				if (value.contains('\0')) return {};
				return value;
			};
			auto id = text(1), instance = text(7);
			if (!id || id->empty() || !instance) return {};
			auto number = [row](int column)
			{
				return std::uint64_t(sqlite3_column_int64(row, column));
			};
			PlanEvidence evidence{number(4), number(5), number(6), std::string(*instance)};
			if ((evidence.copy && instance->empty()) ||
				plan_proof(*id, revision, stamp, evidence, number(8)) != number(9))
				return {};
			return evidence;
		}

		// One snapshot for the authored revision and its optional candidate. Bound
		// the blob in SQLite before materializing any bytes from a damaged row.
		std::expected<Statement, Fault> find_plan(sqlite3* db, BuildReceipt const& key, std::uint64_t stamp)
		{
			auto sql = std::format(R"sql(
				SELECT {},CASE WHEN g.revision=?2 AND (?3=0 OR p.stamp=?3)
				               AND length(p.result) BETWEEN 5 AND ?4 THEN p.result END,g.revision
				FROM build_group AS g LEFT JOIN build_plan AS p ON p.id=g.id AND p.revision=g.revision
				WHERE g.id=?1
			)sql",
				proof_columns);
			auto query = prepare(db, sql.c_str());
			if (!query || !bind(query.get(), 1, key.id) || sqlite3_bind_int64(query.get(), 2, key.revision) ||
				sqlite3_bind_int64(query.get(), 3, sqlite3_int64(stamp)) ||
				sqlite3_bind_int(query.get(), 4, max_reply + 4))
				return failed;
			auto rc = sqlite3_step(query.get());
			if (rc == SQLITE_DONE) return std::unexpected(Fault::expired);
			if (rc != SQLITE_ROW) return failed;
			if (std::uint64_t(sqlite3_column_int64(query.get(), 11)) != key.revision)
				return std::unexpected(Fault::conflict);
			return query;
		}

		std::string_view plan_frame(sqlite3_stmt* row)
		{
			auto* data = static_cast<char const*>(sqlite3_column_blob(row, 10));
			auto size = sqlite3_column_bytes(row, 10);
			if (!data || size <= 4 || payload_size(data) != unsigned(size - 4)) return {};
			std::string_view bytes(data, size);
			if (content_revision(bytes) != std::uint64_t(sqlite3_column_int64(row, 8))) return {};
			return bytes;
		}

		bool matches_basis(FormaPlan const& plan, PlanEvidence const& evidence)
		{
			if (evidence.instance.size() > 256 || evidence.instance.contains('\0')) return false;
			if (evidence.copy) return plan.basis == FormaPlan::Basis::owned && !evidence.instance.empty();
			return plan.basis == FormaPlan::Basis::snapshot;
		}
	} // namespace

	Answer Store::read_plan(ReadPlan const& key, PlanEvidence& evidence) const
	{
		evidence = {};
		auto expired = std::unexpected(Fault::expired);
		if (db_->version < 8 || !key.stamp) return expired;
		auto query = find_plan(db_->handle, key.group, key.stamp);
		if (!query) return std::unexpected(query.error());
		auto* row = query->get();
		if (sqlite3_column_type(row, 0) == SQLITE_NULL) return expired;
		if (std::uint64_t(sqlite3_column_int64(row, 0)) != key.stamp) return std::unexpected(Fault::conflict);
		// Only a matching row can be reported as damaged.
		auto damaged = std::unexpected(Fault::invalid);
		auto proof = read_proof(row);
		if (!proof) return damaged;
		auto bytes = plan_frame(row);
		if (bytes.empty()) return damaged;
		auto reply = response(bytes.substr(4));
		if (!reply || reply->id != plan_schema || !reply->result) return damaged;
		auto* plan = std::get_if<FormaPlan>(&*reply->result);
		if (!plan || !plan->saved || plan->saved->id != key.group.id || plan->saved->revision != key.group.revision ||
			plan->plan_stamp != key.stamp || !matches_basis(*plan, *proof))
			return damaged;
		evidence = std::move(*proof);
		return std::move(reply->result);
	}

	Answer Store::save_plan(FormaPlan value, PlanEvidence evidence, std::stop_token valid, bool& changed)
	{
		changed = false;
		if (!value.saved || value.plan_stamp || !matches_basis(value, evidence)) return std::unexpected(Fault::invalid);
		if (valid.stop_requested()) return std::unexpected(Fault::conflict);
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		Response reply{plan_schema, std::move(value)};
		auto& plan = std::get<FormaPlan>(*reply.result);
		auto const& key = *plan.saved;
		bool same = false;
		{
			auto prior = find_plan(db, key, 0);
			if (!prior) return std::unexpected(prior.error() == Fault::expired ? Fault::conflict : prior.error());
			auto* row = prior->get();
			auto previous = read_proof(row);
			// Authoritative absence retires the copy before a replacement can
			// commit. An inventory gap alone cannot demote a verified plan.
			if (previous && previous->copy && !evidence.copy) return std::unexpected(Fault::busy);
			if (previous == evidence)
			{
				plan.plan_stamp = sqlite3_column_int64(row, 0);
				auto bytes = plan_frame(row);
				same = !bytes.empty() && bytes == frame(reply);
			}
		}
		if (!same)
		{
			// AUTOINCREMENT never reissues a committed stamp, even after the last
			// candidate is discarded. Include it in the typed result and the proof.
			auto insert = prepare(db, R"sql(
				INSERT OR REPLACE INTO build_plan(id,revision,schema,equipment,mods,copy,instance)
				VALUES(?,?,?,?,?,?,?)
			)sql");
			auto* s = insert.get();
			if (!s || !bind(s, 1, key.id) || sqlite3_bind_int64(s, 2, key.revision) ||
				sqlite3_bind_int(s, 3, plan_schema) || sqlite3_bind_int64(s, 4, sqlite3_int64(evidence.equipment)) ||
				sqlite3_bind_int64(s, 5, sqlite3_int64(evidence.mods)) ||
				sqlite3_bind_int64(s, 6, sqlite3_int64(evidence.copy)) || !service::bind(s, 7, evidence.instance) ||
				sqlite3_step(s) != SQLITE_DONE)
				return failed;
			plan.plan_stamp = sqlite3_last_insert_rowid(db);
			auto bytes = frame(reply);
			if (bytes.empty() || !response(std::string_view(bytes).substr(4))) return std::unexpected(Fault::invalid);
			auto digest = content_revision(bytes);
			auto proof = plan_proof(key.id, key.revision, plan.plan_stamp, evidence, digest);
			auto update = prepare(db, "UPDATE build_plan SET digest=?,proof=?,result=? WHERE stamp=?");
			if (!update || sqlite3_bind_int64(update.get(), 1, sqlite3_int64(digest)) ||
				sqlite3_bind_int64(update.get(), 2, sqlite3_int64(proof)) ||
				sqlite3_bind_blob(update.get(), 3, bytes.data(), int(bytes.size()), SQLITE_STATIC) ||
				sqlite3_bind_int64(update.get(), 4, plan.plan_stamp) || sqlite3_step(update.get()) != SQLITE_DONE ||
				sqlite3_changes(db) != 1)
				return failed;
		}
		if (valid.stop_requested()) return std::unexpected(Fault::conflict);
		if (!run(db, "COMMIT")) return failed;
		changed = !same;
		return std::move(reply.result);
	}

	Answer Store::discard_plan(ReadPlan const& key, bool& changed)
	{
		changed = false;
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		auto check = current(key.group);
		if (!check) return check;
		auto remove = prepare(db, "DELETE FROM build_plan WHERE id=? AND revision=? AND stamp=?");
		if (!remove || !bind(remove.get(), 1, key.group.id) ||
			sqlite3_bind_int64(remove.get(), 2, key.group.revision) || sqlite3_bind_int64(remove.get(), 3, key.stamp) ||
			sqlite3_step(remove.get()) != SQLITE_DONE)
			return failed;
		if (!sqlite3_changes(db)) return std::unexpected(Fault::conflict);
		if (!run(db, "COMMIT")) return failed;
		changed = true;
		return check;
	}

	Answer Store::retire_plans(std::function<bool(PlanEvidence const&)> const& invalid, bool& changed)
	{
		changed = false;
		if (!invalid) return std::unexpected(Fault::invalid);
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		auto sql = std::format("SELECT {} FROM build_plan AS p", proof_columns);
		auto scan = prepare(db, sql.c_str());
		if (!scan) return failed;
		std::vector<sqlite3_int64> retired;
		int rc{};
		while ((rc = sqlite3_step(scan.get())) == SQLITE_ROW)
		{
			auto proof = read_proof(scan.get());
			if (!proof || invalid(*proof)) retired.push_back(sqlite3_column_int64(scan.get(), 0));
		}
		if (rc != SQLITE_DONE) return failed;
		auto remove = prepare(db, "DELETE FROM build_plan WHERE stamp=?");
		for (auto stamp : retired)
		{
			if (!remove || sqlite3_reset(remove.get()) || sqlite3_bind_int64(remove.get(), 1, stamp) ||
				sqlite3_step(remove.get()) != SQLITE_DONE || sqlite3_changes(db) != 1)
				return failed;
		}
		if (!run(db, "COMMIT")) return failed;
		changed = !retired.empty();
		return Builds{};
	}

	Answer Store::commit(EditBuild const& edit, bool& changed)
	{
		changed = false;
		auto timestamp = issued(edit.identity);
		if (!timestamp) return std::unexpected(Fault::invalid);
		using namespace std::chrono;
		auto now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
		if (*timestamp < now - 86400 || *timestamp > now + 60) return std::unexpected(Fault::expired);
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		BuildReceipt receipt{edit.id, edit.revision + 1};
		// The logical command excludes wire correlation and transport versions.
		auto intent = std::to_string(int(edit.kind)) + ":" + std::to_string(edit.revision);
		for (auto* field : {&edit.id, &edit.name, &edit.definition, &edit.member, &edit.document})
		{
			intent += '\0';
			intent += *field;
		}
		if (!edit.initial_baseline.empty())
		{
			intent += '\0';
			intent += edit.initial_baseline;
		}
		{
			auto replay = prepare(db, "SELECT intent,revision FROM build_receipt WHERE identity=?");
			if (!replay || !bind(replay.get(), 1, edit.identity)) return failed;
			auto rc = sqlite3_step(replay.get());
			if (rc == SQLITE_ROW)
			{
				auto* prior = static_cast<char const*>(sqlite3_column_blob(replay.get(), 0));
				if (!prior || std::string_view(prior, sqlite3_column_bytes(replay.get(), 0)) != intent)
					return std::unexpected(Fault::reused_id);
				if (sqlite3_column_type(replay.get(), 1) != SQLITE_NULL)
					receipt.revision = sqlite3_column_int64(replay.get(), 1);
				return receipt;
			}
			if (rc != SQLITE_DONE) return failed;
		}
		auto conflict = std::unexpected(Fault::conflict);
		// Seeding a new group uses the same validation and size checks as later
		// edits. Only the final document and a single revision become visible.
		bool creating = edit.kind == BuildEdit::create;
		auto revision = creating ? receipt.revision : edit.revision;
		auto apply = [&](BuildEdit kind, std::string const& member, std::string const& doc) -> Answer
		{
			std::string path;
			bool duplicate = false;
			if (kind == BuildEdit::put_member || kind == BuildEdit::remove_member)
			{
				auto pos = prepare(db, R"sql(
                SELECT m.key FROM build_group AS g,json_each(g.document,'$.members') AS m
                WHERE g.id=? AND g.revision=? AND json_extract(m.value,'$.id')=?
            )sql");
				if (!pos || !bind(pos.get(), 1, edit.id) || sqlite3_bind_int64(pos.get(), 2, revision) ||
					!bind(pos.get(), 3, member))
					return failed;
				auto rc = sqlite3_step(pos.get());
				if (rc == SQLITE_ROW)
				{
					path = "$.members[" + std::to_string(sqlite3_column_int(pos.get(), 0)) + "]";
					duplicate = kind == BuildEdit::put_member;
					if (sqlite3_step(pos.get()) != SQLITE_DONE) return failed;
				}
				else if (rc != SQLITE_DONE) return failed;
				else if (kind == BuildEdit::remove_member) return conflict;
				else path = "$.members[#]";
			}
			else if (kind == BuildEdit::baseline) path = "$.baseline";
			else path = kind == BuildEdit::rename ? "$.name" : "$.options";
			if (!doc.empty())
			{
				auto validate = prepare(db, R"sql(
                SELECT CASE WHEN json_valid(?1) THEN json_type(?1)='object' AND
                    (?2='' OR (json_extract(?1,'$.id')=?2 AND json_type(?1,'$.snapshot')='object'))
                ELSE 0 END
            )sql");
				if (!validate || !bind(validate.get(), 1, doc) || !bind(validate.get(), 2, member) ||
					sqlite3_step(validate.get()) != SQLITE_ROW)
					return failed;
				if (!sqlite3_column_int(validate.get(), 0)) return std::unexpected(Fault::invalid);
			}
			if (kind == BuildEdit::baseline || kind == BuildEdit::put_member)
			{
				auto target = prepare(db, R"sql(
                SELECT COALESCE(CASE WHEN ?4='$.baseline' THEN
                         json_extract(?1,'$.definition_id')=json_extract(document,'$.definition_id')
                         AND json_type(?1,'$.instance_id')='text' AND length(json_extract(?1,'$.instance_id'))>0
                         AND json_type(?1,'$.topology.regions')='array'
                       ELSE (?5=0 AND json_type(?1,'$.snapshot.definition_id') IS NULL) OR
                            json_extract(?1,'$.snapshot.definition_id')=json_extract(document,'$.definition_id')
                       END,0)
                FROM build_group WHERE id=?2 AND revision=?3
            )sql");
				if (!target || !bind(target.get(), 1, doc) || !bind(target.get(), 2, edit.id) ||
					sqlite3_bind_int64(target.get(), 3, revision) || !service::bind(target.get(), 4, path) ||
					sqlite3_bind_int(target.get(), 5, creating))
					return failed;
				int rc = sqlite3_step(target.get());
				if (rc == SQLITE_DONE) return conflict;
				if (rc != SQLITE_ROW) return failed;
				if (!sqlite3_column_int(target.get(), 0)) return std::unexpected(Fault::invalid);
			}
			if (duplicate)
			{
				// Display metadata and XP can change independently of the loadout.
				// Never replace the original, even on an incompatible ID collision.
				auto match = prepare(db, R"sql(
                WITH saved(value) AS (
                    SELECT json_extract(document,?3) FROM build_group WHERE id=?1 AND revision=?2
                )
                SELECT value=json(?4) OR (
                    json_extract(value,'$.kind')=json_extract(?4,'$.kind') AND
                    length(json_extract(value,'$.snapshot.fingerprint'))=64 AND
                    json_extract(value,'$.snapshot.fingerprint')=json_extract(?4,'$.snapshot.fingerprint')
                ) FROM saved
            )sql");
				if (!match || !bind(match.get(), 1, edit.id) || sqlite3_bind_int64(match.get(), 2, revision) ||
					!service::bind(match.get(), 3, path) || !service::bind(match.get(), 4, doc) ||
					sqlite3_step(match.get()) != SQLITE_ROW)
					return failed;
				if (!sqlite3_column_int(match.get(), 0)) return conflict;
				receipt.revision = revision;
				return receipt;
			}
			auto update = prepare(db, R"sql(
            UPDATE build_group SET revision=?7,
                document=json_set(CASE WHEN ?3='$.baseline' THEN
                                          json_set(document,?3,json(?4),'$.instance_id',json_extract(?4,'$.instance_id'))
                                       WHEN ?4<>'' THEN json_set(document,?3,json(?4))
                                       WHEN ?5<>'' THEN json_set(document,?3,?5)
                                       ELSE json_remove(document,?3) END,
                                  '$.revision',?7,'$.updated_at',?6)
            WHERE id=?1 AND revision=?2 RETURNING length(CAST(document AS BLOB))
        )sql");
			if (!update || !bind(update.get(), 1, edit.id) || sqlite3_bind_int64(update.get(), 2, revision) ||
				!service::bind(update.get(), 3, path) || !bind(update.get(), 4, doc) ||
				!bind(update.get(), 5, edit.name) || sqlite3_bind_int64(update.get(), 6, now * 1000) ||
				sqlite3_bind_int64(update.get(), 7, receipt.revision))
				return failed;
			auto rc = sqlite3_step(update.get());
			if (rc == SQLITE_DONE) return conflict;
			if (rc != SQLITE_ROW) return failed;
			if (sqlite3_column_int64(update.get(), 0) > max_reply - 4096) return std::unexpected(Fault::invalid);
			if (sqlite3_step(update.get()) != SQLITE_DONE) return failed;
			return receipt;
		};
		if (creating)
		{
			auto add = prepare(db, R"sql(
            INSERT INTO build_group(id,revision,document)
            SELECT ?1,1,json_object('schema',1,'id',?1,'revision',1,'name',?2,'definition_id',?3,
                   'members',json_array(),'options',json_object(),'created_at',?4,'updated_at',?4)
            WHERE NOT EXISTS(SELECT 1 FROM retired_group WHERE id=?1)
            ON CONFLICT(id) DO NOTHING
        )sql");
			if (!add || !bind(add.get(), 1, edit.id) || !bind(add.get(), 2, edit.name) ||
				!bind(add.get(), 3, edit.definition) || sqlite3_bind_int64(add.get(), 4, now * 1000) ||
				sqlite3_step(add.get()) != SQLITE_DONE)
				return failed;
			if (!sqlite3_changes(db)) return conflict;
			if (!edit.initial_baseline.empty())
			{
				auto result = apply(BuildEdit::baseline, {}, edit.initial_baseline);
				if (!result) return result;
			}
			if (!edit.member.empty())
			{
				auto result = apply(BuildEdit::put_member, edit.member, edit.document);
				if (!result) return result;
			}
		}
		else if (edit.kind == BuildEdit::erase)
		{
			auto del = prepare(db, "DELETE FROM build_group WHERE id=? AND revision=?");
			if (!del || !bind(del.get(), 1, edit.id) || sqlite3_bind_int64(del.get(), 2, edit.revision) ||
				sqlite3_step(del.get()) != SQLITE_DONE)
				return failed;
			if (!sqlite3_changes(db)) return conflict;
			auto retired = prepare(db, "INSERT INTO retired_group VALUES(?)");
			if (!retired || !bind(retired.get(), 1, edit.id) || sqlite3_step(retired.get()) != SQLITE_DONE)
				return failed;
		}
		else
		{
			auto result = apply(edit.kind, edit.member, edit.document);
			if (!result) return result;
		}
		if (receipt.revision != edit.revision)
		{
			auto clear = prepare(db, "DELETE FROM build_plan WHERE id=?");
			if (!clear || !bind(clear.get(), 1, edit.id) || sqlite3_step(clear.get()) != SQLITE_DONE) return failed;
		}
		auto insert = prepare(db, "INSERT INTO build_receipt(identity,issued,intent,revision) VALUES(?,?,?,?)");
		auto retire = prepare(db, "DELETE FROM build_receipt WHERE issued<?");
		if (!insert || !bind(insert.get(), 1, edit.identity) || sqlite3_bind_int64(insert.get(), 2, *timestamp) ||
			sqlite3_bind_blob(insert.get(), 3, intent.data(), int(intent.size()), SQLITE_TRANSIENT) ||
			sqlite3_bind_int64(insert.get(), 4, receipt.revision) || sqlite3_step(insert.get()) != SQLITE_DONE ||
			!retire || sqlite3_bind_int64(retire.get(), 1, now - 86400) || sqlite3_step(retire.get()) != SQLITE_DONE ||
			!run(db, "COMMIT"))
			return failed;
		changed = receipt.revision != edit.revision;
		return receipt;
	}

	Answer Store::record(Game game, ReportHealth const& report)
	{
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		auto clear = prepare(db, "DELETE FROM incidents WHERE game=? AND name=?");
		auto archive = prepare(db, R"sql(
        INSERT INTO resolved_incident(game,name,build,detail,first,last,count,resolved)
        SELECT game,name,build,detail,first,last,count,unixepoch() FROM incidents WHERE game=? AND name=?
    )sql");
		auto add = prepare(db, R"sql(
        INSERT INTO incidents VALUES(?,?,?,?,unixepoch(),unixepoch(),1)
        ON CONFLICT(game,name) DO UPDATE SET
            build=excluded.build,detail=excluded.detail,last=excluded.last,count=count+1
    )sql");
		if (!archive || !clear || !add) return failed;
		bool archived = false, changed = false;
		for (auto& row : report.checks)
		{
			if (!row.passed) continue;
			if (*row.passed)
			{
				if (sqlite3_reset(archive.get()) || sqlite3_bind_int(archive.get(), 1, int(game)) ||
					!bind(archive.get(), 2, row.name) || sqlite3_step(archive.get()) != SQLITE_DONE)
					return failed;
				archived |= sqlite3_changes(db) != 0;
			}
			auto* stmt = *row.passed ? clear.get() : add.get();
			if (sqlite3_reset(stmt) || sqlite3_bind_int(stmt, 1, int(game)) || !bind(stmt, 2, row.name) ||
				(!*row.passed && (!bind(stmt, 3, report.build) || !bind(stmt, 4, row.detail))) ||
				sqlite3_step(stmt) != SQLITE_DONE)
				return failed;
			changed |= sqlite3_changes(db) != 0;
		}
		if (archived)
		{
			auto prune = prepare(db, R"sql(
            DELETE FROM resolved_incident WHERE game=?1 AND id <=
                (SELECT id FROM resolved_incident WHERE game=?1 ORDER BY id DESC LIMIT 1 OFFSET 1024)
        )sql");
			if (!prune || sqlite3_bind_int(prune.get(), 1, int(game)) || sqlite3_step(prune.get()) != SQLITE_DONE)
				return failed;
		}
		if (report.capture)
		{
			auto& c = *report.capture;
			if (c.elapsed_ms > INT64_MAX || c.read_bytes > INT64_MAX || c.written_bytes > INT64_MAX ||
				c.expires_ms > INT64_MAX)
				return failed;
			auto save = prepare(db, R"sql(
            INSERT OR REPLACE INTO capture_observation
                (game,result,updated_ms,job,state,directory,error,elapsed_ms,read_bytes,written_bytes,expires_ms)
            VALUES(?,?,CAST(unixepoch('subsec')*1000 AS INTEGER),?,?,?,?,?,?,?,?)
        )sql");
			// An armed request must not overwrite the previous completed result.
			for (int result = 0; result <= int(c.finished()); ++result)
			{
				auto* stmt = save.get();
				if (!stmt || sqlite3_reset(stmt) || sqlite3_bind_int(stmt, 1, int(game)) ||
					sqlite3_bind_int(stmt, 2, result) || !bind(stmt, 3, c.job) || !bind(stmt, 4, c.state) ||
					!bind(stmt, 5, c.directory) || !bind(stmt, 6, c.error) ||
					sqlite3_bind_int64(stmt, 7, c.elapsed_ms) || sqlite3_bind_int64(stmt, 8, c.read_bytes) ||
					sqlite3_bind_int64(stmt, 9, c.written_bytes) || sqlite3_bind_int64(stmt, 10, c.expires_ms) ||
					sqlite3_step(stmt) != SQLITE_DONE)
					return failed;
			}
		}
		// Never silently evict an unresolved failure.
		auto size = prepare(db, "SELECT count(*) FROM incidents WHERE game=?");
		if (!size || sqlite3_bind_int(size.get(), 1, int(game)) || sqlite3_step(size.get()) != SQLITE_ROW ||
			sqlite3_column_int(size.get(), 0) > 1024 || !run(db, "COMMIT"))
			return failed;
		auto& revisions = db_->revisions[game];
		if (changed) ++revisions.incidents;
		if (report.capture) ++revisions.captures;
		return Receipt{};
	}

	Answer Store::incidents(ReadIncidents op) const
	{
		auto result = read_issues(db_->handle, op);
		if (!result) return failed;
		return std::move(*result);
	}

	Outcome Store::commit(std::uint64_t epoch, SetNotifications const& change)
	{
		auto timestamp = issued(change.identity);
		if (!timestamp) return std::unexpected(Fault::invalid);
		using namespace std::chrono;
		auto now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
		auto cutoff = now - 86400;
		if (*timestamp < cutoff || *timestamp > now + 60) return std::unexpected(Fault::expired);
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		auto const expected = change.expected ? std::to_string(*change.expected) : std::string{};
		// Read the filters at the original revision, not at the current one.
		{
			auto find = prepare(
				db, "SELECT precondition,mode,revision,changed_filters FROM notification_receipt WHERE identity=?");
			if (!find || !bind(find.get(), 1, change.identity)) return failed;
			int code = sqlite3_step(find.get());
			if (code == SQLITE_ROW)
			{
				auto* value = sqlite3_column_text(find.get(), 0);
				if (!value) return failed;
				if (expected != reinterpret_cast<char const*>(value) ||
					sqlite3_column_int(find.get(), 1) != int(change.mode))
					return std::unexpected(Fault::reused_id);
				auto revision = sqlite3_column_int64(find.get(), 2);
				auto receipt = read_filters({{epoch, std::uint64_t(revision)}, change.mode, {}});
				if (!receipt) return failed;
				if (bool(sqlite3_column_int(find.get(), 3)) != !change.filters.empty() ||
					(!change.filters.empty() && change.filters != receipt->filters))
					return std::unexpected(Fault::reused_id);
				return receipt;
			}
			if (code != SQLITE_DONE) return failed;
		}
		auto current = load(epoch);
		if (!current) return failed;
		if (change.expected && *change.expected != current->cursor.revision) return std::unexpected(Fault::conflict);
		auto update = prepare(db, "UPDATE notification_policy SET mode=?,revision=revision+1 WHERE singleton=1");
		if (!update || sqlite3_bind_int(update.get(), 1, int(change.mode)) || sqlite3_step(update.get()) != SQLITE_DONE)
			return failed;
		auto insert = prepare(db, "INSERT INTO notification_receipt VALUES(?,?,?,?,?,?)");
		auto revision = current->cursor.revision + 1;
		if (!insert || !bind(insert.get(), 1, change.identity) || sqlite3_bind_int64(insert.get(), 2, *timestamp) ||
			!bind(insert.get(), 3, expected) || sqlite3_bind_int(insert.get(), 4, int(change.mode)) ||
			sqlite3_bind_int64(insert.get(), 5, revision) ||
			sqlite3_bind_int(insert.get(), 6, !change.filters.empty()) || sqlite3_step(insert.get()) != SQLITE_DONE)
			return failed;
		current->cursor.revision = revision;
		current->mode = change.mode;
		if (!change.filters.empty())
		{
			current->filters = change.filters;
			if (!save_filters(db, *current)) return failed;
		}
		auto retire = prepare(db, "DELETE FROM notification_receipt WHERE issued<?");
		if (!retire || sqlite3_bind_int64(retire.get(), 1, cutoff) || sqlite3_step(retire.get()) != SQLITE_DONE ||
			!run(db, R"sql(
            DELETE FROM notification_filter WHERE since < (
                SELECT max(since) FROM notification_filter WHERE since<=
                (SELECT min(revision) FROM notification_receipt)
            );
            COMMIT;
        )sql"))
			return failed;
		return current;
	}
} // namespace retinue::service
