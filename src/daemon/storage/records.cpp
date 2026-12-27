module;
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <utility>
#include <vector>

module retinue.daemon.storage.store;

namespace retinue::service
{
	Answer Store::records(Game game, bool captures, HistoryRecords& rows) const
	{
		auto& revisions = db_->revisions[game];
		rows.revision = captures ? revisions.captures : revisions.incidents;
		auto query = prepare(db_->handle, captures ? R"sql(
            SELECT job,state,directory,error,elapsed_ms,read_bytes,written_bytes,result,updated_ms,expires_ms
            FROM capture_observation WHERE game=? ORDER BY result
        )sql" :
													 R"sql(
            SELECT name,build,detail,first,last,count,NULL AS resolved,0 AS id FROM incidents WHERE game=?1
            UNION ALL
            SELECT name,build,detail,first,last,count,resolved,id FROM resolved_incident WHERE game=?1
            ORDER BY last DESC,name,id DESC
        )sql");
		auto* stmt = query.get();
		if (!stmt || sqlite3_bind_int(stmt, 1, int(game))) return failed;
		auto text = [stmt](int i) -> std::string
		{
			auto* bytes = sqlite3_column_text(stmt, i);
			return bytes ? std::string(reinterpret_cast<char const*>(bytes), sqlite3_column_bytes(stmt, i)) :
			               std::string{};
		};
		auto number = [stmt](int i)
		{
			return std::uint64_t(sqlite3_column_int64(stmt, i));
		};
		int status;
		while ((status = sqlite3_step(stmt)) == SQLITE_ROW)
		{
			if (captures)
			{
				if (rows.captures.size() >= 2) return failed;
				rows.captures.push_back(
					{{text(0), text(1), text(2), text(3), number(4), number(5), number(6), number(9)}, number(7) != 0,
						number(8)});
			}
			else
			{
				if (rows.issues.size() >= 2048) return failed;
				rows.issues.push_back({{text(0), text(1), text(2), number(3), number(4), number(5)},
					sqlite3_column_type(stmt, 6) == SQLITE_NULL ? std::nullopt : std::optional{number(6)}});
			}
		}
		if (status != SQLITE_DONE) return failed;
		if (captures)
		{
			auto error = prepare(db_->handle, "SELECT detail FROM incidents WHERE game=? AND name='equipment_pools'");
			if (!error || sqlite3_bind_int(error.get(), 1, int(game))) return failed;
			status = sqlite3_step(error.get());
			if (status == SQLITE_ROW)
			{
				auto* reason = sqlite3_column_text(error.get(), 0);
				rows.equipment_error =
					reason && *reason ? reinterpret_cast<char const*>(reason) : "Equipment read failed";
			}
			else if (status != SQLITE_DONE) return failed;
		}
		return Receipt{};
	}
} // namespace retinue::service
