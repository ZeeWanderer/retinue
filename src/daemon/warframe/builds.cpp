module;
#include <expected>
#include <format>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <variant>

module retinue.daemon.warframe.service;
import retinue.operations;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;

namespace retinue::service
{
	namespace
	{
		std::string prefix(Cursor edition)
		{
			return std::format("{}:{}:", edition.epoch, edition.revision);
		}
	} // namespace

	void Warframe::request(Ticket id, ReadBuilds op)
	{
		if (op.applied == build_cursor_)
		{
			build_waiters_.insert(id);
			return;
		}
		Cursor expected;
		if (!op.after.empty())
		{
			auto key = prefix(build_cursor_);
			if (!op.after.starts_with(key)) return publish_(id, std::unexpected(Fault::conflict));
			op.after.erase(0, key.size());
			if (op.after.empty() || op.after.size() > 256) return publish_(id, std::unexpected(Fault::invalid));
			expected = build_cursor_;
		}
		writes_.accept([op = std::move(op)](Store& db) { return db.groups(op); },
			[this, id, expected](Answer answer)
			{
				// A commit already queued at admission may have run ahead of this read.
				// Writes delivers each completion before starting the next operation.
				if (expected.epoch && expected != build_cursor_) return publish_(id, std::unexpected(Fault::conflict));
				if (answer)
				{
					auto& page = std::get<Builds>(*answer);
					page.cursor = build_cursor_;
					if (!page.next.empty()) page.next = prefix(page.cursor) + page.next;
				}
				publish_(id, std::move(answer));
			});
	}

	void Warframe::builds_changed()
	{
		++build_cursor_.revision;
		for (auto waiter : std::exchange(build_waiters_, {})) request(waiter, ReadBuilds{});
	}

	void Warframe::request(Ticket id, EditBuild op)
	{
		auto changed = std::make_shared<bool>();
		writes_.accept([op = std::move(op), changed](Store& db) { return db.commit(op, *changed); },
			[this, id, changed](Answer result)
			{
				// A disconnected writer still owns an accepted edit; a receipt replay does not.
				if (*changed) builds_changed();
				publish_(id, std::move(result));
			});
	}
} // namespace retinue::service
