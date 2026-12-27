module;
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <sqlite3.h>

module retinue.daemon.storage.store;

namespace retinue::service
{
	namespace
	{
		std::string_view column(sqlite3_stmt* stmt, int index)
		{
			auto* text = sqlite3_column_text(stmt, index);
			if (!text) return {};
			return {reinterpret_cast<char const*>(text), std::size_t(sqlite3_column_bytes(stmt, index))};
		}
	} // namespace

	// Only reserve() may grant permission to send. A prior receipt, even one
	// with unknown outcome, never grants it a second time.
	Answer Store::effect(std::string const& scope, std::string const& id, std::string const& intent) const
	{
		auto query = prepare(db_->handle, "SELECT intent,state FROM remote_effect WHERE scope=? AND identity=?");
		if (!query || !bind(query.get(), 1, scope) || !bind(query.get(), 2, id)) return failed;
		auto rc = sqlite3_step(query.get());
		if (rc == SQLITE_DONE) return std::unexpected(Fault::expired);
		if (rc != SQLITE_ROW) return failed;
		if (!intent.empty() && column(query.get(), 0) != intent) return std::unexpected(Fault::reused_id);
		return EffectReceipt{id, EffectState(sqlite3_column_int(query.get(), 1))};
	}

	Answer Store::reserve(EffectIntent const& edit)
	{
		auto timestamp = issued(edit.identity);
		if (!timestamp || edit.scope.empty() || edit.intent.empty() || edit.desired.empty())
			return std::unexpected(Fault::invalid);
		auto* db = db_->handle;
		if (!run(db, "BEGIN IMMEDIATE")) return failed;
		Transaction guard{db};
		auto prior = effect(edit.scope, edit.identity, edit.intent);
		if (prior || prior.error() != Fault::expired) return prior;
		using namespace std::chrono;
		auto now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
		if (*timestamp < now - 86400 || *timestamp > now + 60) return std::unexpected(Fault::expired);
		auto clear = prepare(db, "DELETE FROM remote_effect WHERE state<>0 AND issued<?");
		if (!clear || sqlite3_bind_int64(clear.get(), 1, now - 7 * 86400) || sqlite3_step(clear.get()) != SQLITE_DONE)
			return failed;
		auto insert = prepare(db, "INSERT INTO remote_effect VALUES(?,?,?,?,?,0) ON CONFLICT DO NOTHING");
		if (!insert || !bind(insert.get(), 1, edit.scope) || !bind(insert.get(), 2, edit.identity) ||
			sqlite3_bind_int64(insert.get(), 3, *timestamp) || !bind(insert.get(), 4, edit.intent) ||
			!bind(insert.get(), 5, edit.desired) || sqlite3_step(insert.get()) != SQLITE_DONE)
			return failed;
		if (!sqlite3_changes(db)) return std::unexpected(Fault::conflict);
		if (!run(db, "COMMIT")) return failed;
		return Receipt{};
	}

	Answer Store::settle(std::string const& scope, std::string const& id, EffectState state)
	{
		if (state == EffectState::unknown) return effect(scope, id);
		auto* db = db_->handle;
		auto update = prepare(db, "UPDATE remote_effect SET state=? WHERE scope=? AND identity=? AND state=0");
		if (!update || sqlite3_bind_int(update.get(), 1, int(state)) || !bind(update.get(), 2, scope) ||
			!bind(update.get(), 3, id) || sqlite3_step(update.get()) != SQLITE_DONE)
			return failed;
		if (!sqlite3_changes(db)) return effect(scope, id);
		return EffectReceipt{id, state};
	}

	Answer Store::reconcile(std::string const& scope, std::string const& observed, std::string const& anonymous)
	{
		auto pending = prepare(db_->handle, "SELECT identity,desired FROM remote_effect WHERE scope=? AND state=0");
		if (!pending || !bind(pending.get(), 1, scope)) return failed;
		auto rc = sqlite3_step(pending.get());
		if (rc == SQLITE_DONE) return Receipt{};
		if (rc != SQLITE_ROW) return failed;
		std::string id(column(pending.get(), 0));
		auto desired = column(pending.get(), 1);
		if (id.empty() || desired.empty()) return failed;
		if (desired != observed && desired != anonymous) return EffectReceipt{id, EffectState::unknown};
		pending.reset();
		return settle(scope, id, EffectState::observed);
	}
} // namespace retinue::service
