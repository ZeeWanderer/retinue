module;
#include <algorithm>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>

module retinue.daemon.runtime;
import retinue.daemon.http;
import retinue.daemon.assets;
import retinue.daemon.warframe.service;
import retinue.daemon.poe2.service;
import retinue.daemon.jobs;
import retinue.paths;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.daemon.reads;
import retinue.daemon.sessions;
import retinue.daemon.collectors_p;

namespace retinue::service
{
	struct Runtime::State
	{
		using Ticket = std::uint64_t;
		struct Credit
		{
			std::uint64_t peer, deadline;
			std::move_only_function<void(Ticket)> cancel;
		};
		std::map<Ticket, Credit> credits;
		std::set<Ticket> watchers;
		Ticket next{};
		unsigned desktops{};
		unsigned draining{};
		bool stopping{};
		uv_loop_t* loop{};
		Send send;
		PageSend page;
		Jobs jobs;
		Http http;
		Assets assets;
		Reads reads{jobs, [this](Ticket id, Delivery value)
			{
				auto entry = credits.extract(id);
				if (entry) page(entry.mapped().peer, std::move(value));
			}};
		Writes writes;
		Sessions sessions{[this](Ticket id, Answer value)
			{
				if (collectors.sampling(id)) collectors.sampled(std::move(value));
				else resolve(id, std::move(value));
			}};
		CollectorWatches collectors{sessions, next, [this](Ticket id, Answer value) { resolve(id, std::move(value)); }};
		std::uint64_t started{};
		Notifications policy;
		Warframe warframe;
		Exile poe;

		State(Store& db, Notifications initial)
			: writes(db, jobs), policy(std::move(initial)),
			  warframe(reads, writes, jobs, sessions, policy.cursor.epoch,
				  [this](Ticket id, Answer value) { resolve(id, std::move(value)); }),
			  poe(reads, policy.cursor.epoch, [this](Ticket id, Answer value) { resolve(id, std::move(value)); })
		{
		}

		void resolve(Ticket ticket, Answer answer)
		{
			auto entry = credits.extract(ticket);
			if (entry) send(entry.mapped().peer, std::move(answer));
		}

		void retire(Ticket ticket, bool expired)
		{
			auto entry = credits.extract(ticket);
			if (!entry) return;
			auto& credit = entry.mapped();
			if (credit.cancel) credit.cancel(ticket);
			if (expired) send(credit.peer, std::unexpected(Fault::timeout));
		}

		void apply(Ticket ticket, Answer result)
		{
			auto* updated = result ? std::get_if<Notifications>(&*result) : nullptr;
			if (updated && updated->cursor.revision > policy.cursor.revision)
			{
				policy = *updated;
				if (!stopping) warframe.policy(policy, desktops != 0);
				for (auto waiter : std::exchange(watchers, {})) resolve(waiter, policy);
			}
			resolve(ticket, std::move(result));
		}

		void dispatch(Ticket ticket, int caller, Operation operation, std::optional<Game> producer)
		{
			auto& credit = credits.find(ticket)->second;
			std::visit(
				[&]<class T>(T& op)
				{
					if constexpr (std::is_same_v<T, ObserveStock>)
					{
						if (producer != Game::warframe) return resolve(ticket, std::unexpected(Fault::conflict));
						warframe.observe(ticket, std::move(op));
					}
					else if constexpr (std::is_same_v<T, ObserveExile>)
					{
						if (producer != Game::poe2) return resolve(ticket, std::unexpected(Fault::conflict));
						if (op.process && !sessions.owns(Game::poe2, {int(op.process->pid), op.process->started}))
							return resolve(ticket, std::unexpected(Fault::conflict));
						resolve(ticket, poe.observe(std::move(op)));
					}
					else if constexpr (std::is_same_v<T, RestartExile>)
					{
						if (producer != Game::poe2) return resolve(ticket, std::unexpected(Fault::conflict));
						resolve(ticket, poe.restart(op));
					}
					else if constexpr (std::is_same_v<T, SetLiveSearches>)
					{
						if (producer != Game::poe2) return resolve(ticket, std::unexpected(Fault::conflict));
						resolve(ticket, poe.live(std::move(op)));
					}
					else if constexpr (std::is_same_v<T, ReportHealth>)
					{
						if (!producer) return resolve(ticket, std::unexpected(Fault::conflict));
						if (*producer == Game::warframe && !op.player_sources.empty())
							warframe.sources(std::move(op.player_sources));
						sessions.observe(ticket, *producer, std::move(op), writes);
					}
					else if constexpr (std::is_same_v<T, ReportArtwork>)
					{
						for (auto& row : op.results)
							if (!Assets::valid({row.source, row.name}))
								return resolve(ticket, std::unexpected(Fault::invalid));
						warframe.decoded(ticket, producer.has_value(), std::move(op));
					}
					else if constexpr (std::is_same_v<T, ReadImage>)
					{
						credit.cancel = [this](Ticket id)
						{
							assets.cancel(id);
						};
						assets.read(ticket, std::move(op));
					}
					else if constexpr (std::is_same_v<T, ArtworkCache>)
					{
						if (op.epoch && op.epoch != policy.cursor.epoch)
							return resolve(ticket, std::unexpected(Fault::conflict));
						op.epoch = policy.cursor.epoch;
						credit.cancel = [this](Ticket id)
						{
							assets.cancel(id);
						};
						assets.storage(ticket, op);
					}
					else if constexpr (std::is_same_v<T, ReadCollectors>)
					{
						credit.deadline = uv_now(loop) + 7000;
						credit.cancel = [this, peer = credit.peer](Ticket)
						{
							collectors.disconnect(peer);
						};
						collectors.read(credit.peer, ticket, op);
					}
					else if constexpr (std::is_same_v<T, ReadSession>)
					{
						resolve(ticket, sessions.read(op.game));
					}
					else if constexpr (std::is_same_v<T, ReadIncidents>)
					{
						writes.accept([game = op.game](Store& db) { return db.incidents(game); },
							[this, ticket](Answer result) { resolve(ticket, std::move(result)); });
					}
					else if constexpr (std::is_same_v<T, WatchCommand>)
					{
						credit.cancel = [this](Ticket id)
						{
							sessions.cancel(id);
						};
						sessions.watch(ticket, caller, op.owner);
						if (op.owner.game == Game::warframe) collectors.available();
					}
					else if constexpr (std::is_same_v<T, Command>)
					{
						credit.cancel = [this](Ticket id)
						{
							sessions.cancel(id);
						};
						sessions.command(ticket, std::move(op));
					}
					else if constexpr (std::is_same_v<T, CommandResult>)
					{
						if (!producer) return resolve(ticket, std::unexpected(Fault::conflict));
						if (op.sample && (!collectors.sampling(op.ticket) || *producer != Game::warframe))
							return resolve(ticket, std::unexpected(Fault::expired));
						resolve(ticket, sessions.received(*producer, std::move(op)));
						if (*producer == Game::warframe) collectors.available();
					}
					else if constexpr (std::is_same_v<T, ReadNotifications>)
					{
						resolve(ticket, policy);
					}
					else if constexpr (std::is_same_v<T, WatchNotifications>)
					{
						if (op.applied != policy.cursor) return resolve(ticket, policy);
						watchers.insert(ticket);
						credit.cancel = [this](Ticket id)
						{
							watchers.erase(id);
						};
					}
					else if constexpr (std::is_same_v<T, SetNotifications>)
					{
						writes.accept([epoch = policy.cursor.epoch, edit = std::move(op)](Store& db)
							{ return Answer(db.commit(epoch, edit)); },
							[this, ticket](Answer result) { apply(ticket, std::move(result)); });
					}
					else if constexpr (requires { poe.request(ticket, std::move(op)); })
					{
						credit.cancel = [this](Ticket id)
						{
							poe.cancel(id);
						};
						poe.request(ticket, std::move(op));
					}
					else if constexpr (requires { warframe.request(ticket, std::move(op)); })
					{
						if constexpr (std::is_same_v<T, OverframeSession>)
							if (op.action == OverframeSession::Action::sign_in) credit.deadline = uv_now(loop) + 180000;
						credit.cancel = [this](Ticket id)
						{
							warframe.cancel(id);
						};
						warframe.request(ticket, std::move(op));
					}
					else
					{
						static_assert(std::is_same_v<T, AttachGame> || std::is_same_v<T, AttachDesktop> ||
									  std::is_same_v<T, ReadService> || std::is_same_v<T, SetLifetime>);
						resolve(ticket, std::unexpected(Fault::invalid));
					}
				},
				operation);
		}
	};

	Runtime::Runtime(Store& db, Notifications initial) : state_(std::make_unique<State>(db, std::move(initial))) {}
	Runtime::~Runtime() = default;
	bool Runtime::start(uv_loop_t& loop, std::string const& directory, bool managed, Send send, PageSend page)
	{
		auto& s = *state_;
		s.loop = &loop;
		s.started = uv_now(&loop);
		if (!s.collectors.start(loop, s.policy.cursor.epoch)) return false;
		s.send = std::move(send);
		s.page = std::move(page);
		auto cache = directory;
		auto state_root = directory;
		if (managed)
		{
			auto paths = session::Paths::discover();
			if (paths)
			{
				cache = (paths->cache / "games").string();
				state_root = paths->state.string();
			}
		}
		auto publish = [&s](std::uint64_t ticket, Answer value)
		{
			s.resolve(ticket, std::move(value));
		};
		s.assets.start(s.jobs, s.http, cache + "/artwork", publish,
			[&s](ReadImage const& image, Answer const& result)
			{
				if (image.source != ImageSource::poe_cdn) s.warframe.fetched(image, result);
			});
		auto page_ready = [&s](std::uint64_t ticket, Delivery value)
		{
			s.reads.publish(ticket, std::move(value));
		};
		if (!s.jobs.start(loop) || !s.http.start(loop)) return false;
		s.poe.start(loop, s.jobs, s.http, s.writes, cache + "/poe2", managed);
		return s.warframe.start(
			loop, s.jobs, s.http, cache + "/warframe", directory, managed, std::move(page_ready), state_root);
	}

	void Runtime::serve()
	{
		state_->warframe.policy(state_->policy, false);
	}
	Cursor Runtime::cursor() const
	{
		return state_->policy.cursor;
	}
	ServiceStatus Runtime::status() const
	{
		auto& s = *state_;
		ServiceStatus status{s.policy.cursor.epoch, RETINUE_VERSION, unsigned(s.credits.size()), s.jobs.pending(),
			s.desktops, s.sessions.games()};
		status.uptime_ms = uv_now(s.loop) - s.started;
		auto load = s.http.load();
		status.http_queued = load.queued;
		status.http_active = load.active;
		status.market = s.warframe.market_status();
		return status;
	}
	bool Runtime::idle() const
	{
		auto& s = *state_;
		return s.credits.empty() && s.writes.idle() && s.warframe.idle() && s.policy.mode != Mode::persistent;
	}
	void Runtime::desktop(bool connected)
	{
		auto& s = *state_;
		if (connected ? ++s.desktops == 1 : !--s.desktops) s.warframe.policy(s.policy, connected);
	}
	void Runtime::attach(GameLease lease, int companion, session::ProcessId process)
	{
		state_->sessions.attach(lease, companion, process);
		if (lease.game == Game::warframe) state_->warframe.game(true);
		if (lease.game == Game::poe2) state_->poe.lease(lease);
	}
	void Runtime::submit(std::uint64_t peer, int caller, Operation operation, std::optional<Game> producer)
	{
		auto& s = *state_;
		auto ticket = ++s.next;
		s.credits.emplace(ticket, State::Credit{peer, uv_now(s.loop) + 30000, {}});
		s.dispatch(ticket, caller, std::move(operation), producer);
	}
	void Runtime::disconnect(std::uint64_t peer, std::optional<Game> producer, bool desktop_lease)
	{
		auto& s = *state_;
		auto it = std::ranges::find_if(s.credits, [peer](auto& row) { return row.second.peer == peer; });
		if (it != s.credits.end()) s.retire(it->first, false);
		s.collectors.disconnect(peer);
		if (producer == Game::warframe) s.collectors.detach();
		if (producer) s.sessions.detach(*producer);
		if (producer == Game::warframe) s.warframe.withdraw();
		if (producer == Game::poe2) s.poe.lease({});
		if (desktop_lease) desktop(false);
	}
	void Runtime::tick()
	{
		auto& s = *state_;
		auto now = uv_now(s.loop);
		std::vector<State::Ticket> expired;
		for (auto& [ticket, credit] : s.credits)
			if (now >= credit.deadline) expired.push_back(ticket);
		for (auto ticket : expired) s.retire(ticket, true);
		s.sessions.expire();
		s.warframe.tick();
		s.poe.tick(now);
		s.jobs.expire();
	}
	void Runtime::stop()
	{
		auto& s = *state_;
		s.stopping = true;
		s.credits.clear();
		s.watchers.clear();
		s.collectors.stop();
		s.reads.stop();
		// Both domains can still publish storage outcomes during shutdown.
		s.draining = 2;
		auto drained = [&s]
		{
			if (!--s.draining) s.writes.drain();
		};
		s.warframe.stop(drained);
		s.poe.stop(drained);
		s.assets.stop();
		s.http.stop();
	}
} // namespace retinue::service
