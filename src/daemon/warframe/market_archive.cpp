module;
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <sqlite3.h>
#include <unistd.h>

module retinue.daemon.warframe.market;

namespace retinue::service
{
	std::uint64_t market_time()
	{
		using namespace std::chrono;
		return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
	}

	namespace
	{
		using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
		using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

		Connection open_cache(std::string const& path, int mode)
		{
			sqlite3* db{};
			int code = sqlite3_open_v2(path.c_str(), &db, mode | SQLITE_OPEN_NOFOLLOW, nullptr);
			Connection result(db, sqlite3_close);
			if (code != SQLITE_OK) result.reset();
			else sqlite3_limit(db, SQLITE_LIMIT_LENGTH, (8 << 20) + 1024);
			return result;
		}

		Statement prepare(Connection const& db, char const* sql)
		{
			sqlite3_stmt* stmt{};
			if (db) sqlite3_prepare_v2(db.get(), sql, -1, &stmt, nullptr);
			return Statement(stmt, sqlite3_finalize);
		}

		bool initialize(std::string const& path, MarketObservation const& snapshot)
		{
			// This connection owns an unpublished temporary file. A crash can
			// discard it; the last committed generation remains at its original path.
			auto db = open_cache(path, SQLITE_OPEN_READWRITE);
			if (!db || sqlite3_exec(db.get(), R"sql(
				PRAGMA journal_mode=MEMORY;
				BEGIN;
				CREATE TABLE catalog(source INTEGER PRIMARY KEY, observed INTEGER NOT NULL, body BLOB NOT NULL) STRICT;
				CREATE TABLE summary(
					item TEXT PRIMARY KEY, observed INTEGER NOT NULL,
					ask INTEGER NOT NULL, bid INTEGER NOT NULL, sellers INTEGER NOT NULL, buyers INTEGER NOT NULL
				) STRICT, WITHOUT ROWID;
			)sql",
						   nullptr, nullptr, nullptr) != SQLITE_OK)
				return false;
			auto insert = prepare(db, "INSERT INTO catalog VALUES(?,?,?)");
			return insert && sqlite3_bind_int64(insert.get(), 1, sqlite3_int64(snapshot.source)) == SQLITE_OK &&
			       sqlite3_bind_int64(insert.get(), 2, snapshot.observed) == SQLITE_OK &&
			       sqlite3_bind_blob(insert.get(), 3, snapshot.raw->data(), int(snapshot.raw->size()), SQLITE_STATIC) ==
			           SQLITE_OK &&
			       sqlite3_step(insert.get()) == SQLITE_DONE &&
			       sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK;
		}
	} // namespace

	MarketObservation MarketArchive::read() const
	{
		auto db = open_cache(path, SQLITE_OPEN_READONLY);
		auto row = prepare(db, "SELECT source,observed,body FROM catalog");
		if (!row || sqlite3_step(row.get()) != SQLITE_ROW) return {};
		auto now = market_time();
		auto source = std::uint64_t(sqlite3_column_int64(row.get(), 0));
		auto observed = std::uint64_t(sqlite3_column_int64(row.get(), 1));
		auto* blob = static_cast<char const*>(sqlite3_column_blob(row.get(), 2));
		int size = sqlite3_column_bytes(row.get(), 2);
		if (!source || !observed || observed > now || !blob || size <= 0 || size > (8 << 20)) return {};
		auto raw = std::make_shared<std::string const>(blob, size);
		if (sqlite3_step(row.get()) != SQLITE_DONE) return {};
		auto prices = std::make_shared<Prices>();
		auto rows = prepare(db, R"sql(
			SELECT item,observed,ask,bid,sellers,buyers FROM summary
			WHERE length(CAST(item AS BLOB)) BETWEEN 1 AND 512 AND observed BETWEEN 1 AND ?
			AND sellers BETWEEN 0 AND 128 AND buyers BETWEEN 0 AND 128
			AND ask BETWEEN 0 AND 1000000 AND bid BETWEEN 0 AND 1000000
			AND (ask > 0) = (sellers > 0) AND (bid > 0) = (buyers > 0)
			LIMIT 65536
		)sql");
		if (rows && sqlite3_bind_int64(rows.get(), 1, now) == SQLITE_OK)
		{
			int status;
			while ((status = sqlite3_step(rows.get())) == SQLITE_ROW)
			{
				auto* key = reinterpret_cast<char const*>(sqlite3_column_text(rows.get(), 0));
				if (!key) continue;
				Quote quote{};
				quote.summary.quoted_at = sqlite3_column_int64(rows.get(), 1);
				if (auto ask = sqlite3_column_int(rows.get(), 2)) quote.platinum = ask;
				if (auto bid = sqlite3_column_int(rows.get(), 3)) quote.summary.bid = bid;
				quote.summary.sellers = sqlite3_column_int(rows.get(), 4);
				quote.summary.buyers = sqlite3_column_int(rows.get(), 5);
				prices->emplace(std::string(key, sqlite3_column_bytes(rows.get(), 0)), quote);
			}
			if (status != SQLITE_DONE) prices->clear();
		}
		return {std::move(raw), source, observed, std::move(prices)};
	}

	bool MarketArchive::catalog(MarketObservation const& snapshot, bool unchanged) const
	{
		if (unchanged)
		{
			auto db = open_cache(path, SQLITE_OPEN_READWRITE);
			auto touch = prepare(db, "UPDATE catalog SET observed=? WHERE source=?");
			if (touch && sqlite3_bind_int64(touch.get(), 1, snapshot.observed) == SQLITE_OK &&
				sqlite3_bind_int64(touch.get(), 2, sqlite3_int64(snapshot.source)) == SQLITE_OK &&
				sqlite3_step(touch.get()) == SQLITE_DONE && sqlite3_changes(db.get()) == 1)
				return true;
		}
		// A generation owns both the manifest and its price keys. Replace them
		// together, including when repairing a corrupt disposable database.
		std::error_code error;
		std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
		if (error) return false;
		auto tmp = path + ".XXXXXX";
		int fd = ::mkstemp(tmp.data());
		if (fd < 0) return false;
		if (!::close(fd) && initialize(tmp, snapshot) && !::rename(tmp.c_str(), path.c_str())) return true;
		::unlink(tmp.c_str());
		return false;
	}

	bool MarketArchive::price(std::uint64_t source, std::string const& key, Quote const& quote) const
	{
		auto db = open_cache(path, SQLITE_OPEN_READWRITE);
		auto write = prepare(db, "INSERT OR REPLACE INTO summary SELECT ?,?,?,?,?,? FROM catalog WHERE source=?");
		auto& summary = quote.summary;
		return write && sqlite3_bind_text(write.get(), 1, key.data(), int(key.size()), SQLITE_STATIC) == SQLITE_OK &&
		       sqlite3_bind_int64(write.get(), 2, summary.quoted_at) == SQLITE_OK &&
		       sqlite3_bind_int(write.get(), 3, quote.platinum.value_or(0)) == SQLITE_OK &&
		       sqlite3_bind_int(write.get(), 4, summary.bid.value_or(0)) == SQLITE_OK &&
		       sqlite3_bind_int(write.get(), 5, summary.sellers) == SQLITE_OK &&
		       sqlite3_bind_int(write.get(), 6, summary.buyers) == SQLITE_OK &&
		       sqlite3_bind_int64(write.get(), 7, sqlite3_int64(source)) == SQLITE_OK &&
		       sqlite3_step(write.get()) == SQLITE_DONE && sqlite3_changes(db.get()) == 1;
	}
} // namespace retinue::service
