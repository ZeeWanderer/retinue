module;
#include <cerrno>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

export module retinue.daemon.storage.history;
import retinue.operations;
import retinue.paths;

namespace retinue::service
{
	export inline constexpr int service_schema = 9;

	export Result<Incidents> open_issues(sqlite3* db, Game game)
	{
		constexpr auto sql =
			"SELECT name,build,detail,first,last,count FROM incidents WHERE game=? ORDER BY last DESC,name";
		sqlite3_stmt* stmt{};
		if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr)) return fail(Errc::io, "read incident history");
		std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> query(stmt, sqlite3_finalize);
		if (sqlite3_bind_int(stmt, 1, int(game))) return fail(Errc::io, "select incident history");
		Incidents result;
		int status{};
		auto field = [&](int i)
		{
			return reinterpret_cast<char const*>(sqlite3_column_text(stmt, i));
		};
		while ((status = sqlite3_step(stmt)) == SQLITE_ROW)
		{
			if (result.issues.size() >= 1024 || !field(0) || !field(1) || !field(2) ||
				sqlite3_column_bytes(stmt, 0) > 128 || sqlite3_column_bytes(stmt, 1) > 128 ||
				sqlite3_column_bytes(stmt, 2) > 1024)
				return fail(Errc::decode, "invalid incident history");
			result.issues.emplace_back(field(0), field(1), field(2), sqlite3_column_int64(stmt, 3),
				sqlite3_column_int64(stmt, 4), sqlite3_column_int64(stmt, 5));
		}
		if (status != SQLITE_DONE) return fail(Errc::io, "read incident history");
		return result;
	}

	// The managed socket may be listening while the service is intentionally
	// absent. Never bootstrap, migrate or take the generation's writer lock here.
	export Result<std::optional<Incidents>> saved_issues(Game game)
	{
		auto paths = session::Paths::discover();
		if (!paths) return std::unexpected(paths.error());
		// The installer resolves the service directory, including XDG symlink
		// ancestors. The database leaf itself must never be followed.
		std::error_code error;
		auto directory = std::filesystem::canonical(paths->data / "daemon", error);
		if (error == std::errc::no_such_file_or_directory) return {};
		if (error) return fail(Errc::io, "resolve incident store");
		struct stat st{};
		if (::lstat(directory.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077))
			return fail(Errc::io, "incident directory must be private");
		auto store = directory / "state.db";
		if (::lstat(store.c_str(), &st))
		{
			if (errno == ENOENT) return {};
			return fail(Errc::io, "inspect incident store");
		}
		if (!S_ISREG(st.st_mode) || st.st_uid != geteuid()) return fail(Errc::io, "invalid incident store");
		sqlite3* db{};
		auto code = sqlite3_open_v2(store.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOFOLLOW, nullptr);
		std::unique_ptr<sqlite3, decltype(&sqlite3_close)> owner(db, sqlite3_close);
		if (code) return fail(Errc::io, "open incident history", code);
		sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr);
		sqlite3_busy_timeout(db, 500);
		sqlite3_stmt* stmt{};
		if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &stmt, nullptr))
			return fail(Errc::io, "read incident schema");
		std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> version(stmt, sqlite3_finalize);
		if (sqlite3_step(stmt) != SQLITE_ROW) return fail(Errc::io, "read incident schema");
		auto schema = sqlite3_column_int(stmt, 0);
		if (schema == 2) return {}; // Incident recording began in v3.
		if (schema < 3 || schema > service_schema) return fail(Errc::invalid, "unsupported incident schema");
		auto result = open_issues(db, game);
		if (!result) return std::unexpected(result.error());
		return std::move(*result);
	}
} // namespace retinue::service
