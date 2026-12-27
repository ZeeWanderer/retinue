module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

export module retinue.daemon.sessions;
import retinue.operations;
import retinue.daemon.storage.writes;
import retinue.daemon.storage.store;

export namespace retinue::service
{
	class Sessions
	{
		using Ticket = std::uint64_t;
		struct Live
		{
			GameLease lease;
			int companion;
			Session snapshot;
			Ticket reader{}, command{};
		};
		using Clock = std::chrono::steady_clock;
		struct Waiting
		{
			Ticket id;
			Command op;
			Clock::time_point until;
		};
		std::map<Game, Waiting> waiting_;
		std::map<Game, Live> live_;
		std::function<void(Ticket, Answer)> reply_;

	public:
		explicit Sessions(std::function<void(Ticket, Answer)> reply) : reply_(std::move(reply)) {}

		void attach(GameLease lease, int companion, session::ProcessId process)
		{
			live_.emplace(lease.game, Live{lease, companion, {lease.game, process, {}}});
		}
		void detach(Game game)
		{
			auto node = live_.extract(game);
			if (!node) return;
			// Even an undispatched request belongs to the first lease that attached.
			if (auto wait = waiting_.extract(game)) reply_(wait.mapped().id, std::unexpected(Fault::expired));
			for (auto id : {node.mapped().reader, node.mapped().command})
				if (id) reply_(id, std::unexpected(Fault::expired));
		}
		void expire()
		{
			if (waiting_.empty()) return;
			auto now = Clock::now();
			for (auto game : {Game::warframe, Game::poe2})
			{
				auto it = waiting_.find(game);
				if (it == waiting_.end() || it->second.until > now) continue;
				auto id = it->second.id;
				waiting_.erase(it);
				reply_(id, std::unexpected(Fault::expired));
			}
		}
		void cancel(Ticket id)
		{
			std::erase_if(waiting_, [id](auto const& entry) { return entry.second.id == id; });
			for (auto& [_, live] : live_)
			{
				if (id == live.reader) live.reader = 0;
				if (id == live.command) live.command = 0;
			}
		}

		std::vector<Game> games() const
		{
			std::vector<Game> active;
			for (auto& [game, _] : live_) active.push_back(game);
			return active;
		}
		Session read(Game game) const
		{
			auto it = live_.find(game);
			return it == live_.end() ? Session{game, {}, {}} : it->second.snapshot;
		}
		bool owns(Game game, session::ProcessId id) const
		{
			auto it = live_.find(game);
			return it != live_.end() && it->second.snapshot.process == id;
		}

		void watch(Ticket id, int companion, GameLease owner)
		{
			auto it = live_.find(owner.game);
			if (it == live_.end() || it->second.companion != companion || it->second.lease.epoch != owner.epoch ||
				it->second.lease.lease != owner.lease)
				return reply_(id, std::unexpected(Fault::expired));
			if (it->second.reader) return reply_(id, std::unexpected(Fault::busy));
			it->second.reader = id;
			if (auto wait = waiting_.extract(owner.game))
			{
				auto& pending = wait.mapped();
				if (Clock::now() >= pending.until) return reply_(pending.id, std::unexpected(Fault::expired));
				command(pending.id, std::move(pending.op));
			}
		}
		bool connected(Game game) const
		{
			return live_.contains(game);
		}
		bool ready(Game game) const
		{
			auto it = live_.find(game);
			return it != live_.end() && it->second.reader && !it->second.command;
		}
		void command(Ticket id, Command op)
		{
			auto it = live_.find(op.game);
			if (waiting_.contains(op.game)) return reply_(id, std::unexpected(Fault::busy));
			if (std::exchange(op.wait_for_reader, false) &&
				(it == live_.end() || (!it->second.reader && !it->second.command)))
			{
				auto game = op.game;
				waiting_.emplace(game, Waiting{id, std::move(op), Clock::now() + std::chrono::seconds(3)});
				return;
			}
			if (it == live_.end()) return reply_(id, std::unexpected(Fault::expired));
			auto& live = it->second;
			if (!live.reader || live.command) return reply_(id, std::unexpected(Fault::busy));
			live.command = id;
			reply_(std::exchange(live.reader, 0), Dispatch{id, std::move(op)});
		}
		Answer received(Game game, CommandResult result)
		{
			auto it = live_.find(game);
			if (it == live_.end() || it->second.command != result.ticket) return std::unexpected(Fault::expired);
			auto ticket = std::exchange(it->second.command, 0);
			reply_(ticket, std::move(result));
			return Receipt{};
		}

		void observe(Ticket id, Game game, ReportHealth report, Writes& writes)
		{
			auto it = live_.find(game);
			if (it == live_.end()) return reply_(id, std::unexpected(Fault::expired));
			auto& previous = it->second.snapshot.health;
			ReportHealth change{report.build, false, false, {}};
			for (auto& check : report.checks)
			{
				if (!check.passed) continue;
				if (previous && previous->build == report.build && std::ranges::contains(previous->checks, check))
					continue;
				change.checks.push_back(check);
			}
			if (report.capture && (!previous || previous->capture != report.capture)) change.capture = report.capture;
			if (change.checks.empty() && !change.capture)
			{
				previous = std::move(report);
				return reply_(id, Receipt{});
			}
			auto lease = it->second.lease.lease;
			writes.accept([game, change = std::move(change)](Store& db) { return db.record(game, change); },
				[this, id, game, lease, report = std::move(report)](Answer outcome) mutable
				{
					auto current = live_.find(game);
					if (outcome && current != live_.end() && current->second.lease.lease == lease)
						current->second.snapshot.health = std::move(report);
					reply_(id, std::move(outcome));
				});
		}
	};
} // namespace retinue::service
