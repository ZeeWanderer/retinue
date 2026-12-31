module;
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <uv.h>

export module retinue.daemon.poe2.service;
import retinue.operations;
import retinue.daemon.reads;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;
import retinue.daemon.poe2.trade.service;

namespace retinue::service::exile
{
	class Listings
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Listings(std::uint64_t epoch, Publish);
		~Listings();
		void start(uv_loop_t&, bool managed);
		Answer set(SetLiveSearches);
		void watch(std::uint64_t, WatchLiveSearches);
		void cancel(std::uint64_t);
		void withdraw();
		void stop();
	};

	struct Totals
	{
		std::uint64_t start{};
		std::optional<std::int64_t> xp, gold;
		ExileProgress::Totals last;
		void sample(std::uint64_t, poe2::state::Character const&, bool died);
	};

	class Progress
	{
		Totals session_, visit_;
		std::optional<poe2::state::Zone> zone_;
		std::vector<ExileProgress::Visit> recent_;
		std::deque<std::pair<std::uint64_t, std::uint32_t>> minutes_;
		std::uint64_t completed_{}, town_{}, field_{};
		void finish(std::uint64_t);

	public:
		void loading(std::uint64_t now)
		{
			finish(now);
		}
		ExileProgress advance(std::uint64_t, poe2::state::Snapshot const&, bool died);
	};

	class Player
	{
		struct Event
		{
			std::uint64_t revision;
			ExileEvent data;
		};
		enum class Save
		{
			idle,
			scheduled,
			ready
		};
		using Ticket = std::uint64_t;
		Publish publish_;
		ExileSession state_;
		std::map<Ticket, WatchExile> waiting_;
		std::deque<Event> events_;
		std::uint64_t floor_{}, last_seen_{}, progress_start_{};
		std::string character_;
		Progress progress_;
		Listings& listings_;
		Jobs* jobs_{};
		std::string path_;
		std::uint64_t next_save_{};
		Save save_{};
		bool io_{};
		std::shared_ptr<ExileSession const> pending_;
		std::map<Ticket, bool> readers_;
		std::move_only_function<void()> drained_;

		void checkpoint();
		void history_work();
		void finish_history(std::optional<ExileSession>, bool failed);
		void boundary();
		void advance(ObserveExile const&, bool gap);
		void record(ExileEvent);
		Answer snapshot(WatchExile) const;
		void notify();

	public:
		Player(std::uint64_t epoch, Publish send, Listings& listings) : publish_(std::move(send)), listings_(listings)
		{
			state_.cursor.epoch = epoch;
		}
		void start(Jobs& jobs, std::string path)
		{
			jobs_ = &jobs;
			path_ = std::move(path);
		}
		void tick(std::uint64_t now);
		void lease(std::optional<GameLease>);
		Answer observe(ObserveExile);
		Answer restart(RestartExile);
		void watch(Ticket, WatchExile);
		void cancel(Ticket id)
		{
			waiting_.erase(id);
			readers_.erase(id);
		}
		void stop(std::move_only_function<void()> drained);
		auto const& identity() const
		{
			return state_.identity;
		}
	};
} // namespace retinue::service::exile

export namespace retinue::service
{
	class Exile
	{
		exile::Listings listings_;
		exile::Player player_;
		Trade trade_;
		std::map<std::string, Check> checks_;
		Reads& reads_;
		std::uint64_t epoch_;

	public:
		Exile(Reads& reads, std::uint64_t epoch, Publish send)
			: listings_(epoch, send), player_(epoch, std::move(send), listings_), reads_(reads), epoch_(epoch)
		{
		}
		void start(uv_loop_t& loop, Jobs& jobs, Http& http, Writes& writes, std::string cache, bool managed)
		{
			listings_.start(loop, managed);
			player_.start(jobs, cache + "/session.pb");
			trade_.start(loop, jobs, http, reads_, epoch_, std::move(cache), managed,
				[this, &writes](Check check)
				{
					// Enqueue before the reply so a subsequent doctor read sees it.
					// The first success must also clear a failure from an older daemon.
					auto& last = checks_[check.name];
					// Unlike periodic companion snapshots, a new failed provider
					// attempt is evidence even if its explanation is unchanged.
					if (check.passed == true && last == check) return;
					last = check;
					writes.accept([check = std::move(check)](Store& db)
						{ return db.record(Game::poe2, ReportHealth{RETINUE_VERSION, false, false, {check}}); },
						[this](Answer answer)
						{
							if (!answer) checks_.clear();
						});
				});
		}
		void tick(std::uint64_t now)
		{
			player_.tick(now);
			trade_.tick();
		}
		void request(std::uint64_t ticket, trade::Request op)
		{
			auto& who = player_.identity();
			trade_.read(ticket, std::move(op), who ? who->league : std::string{});
		}
		void lease(std::optional<GameLease> active)
		{
			player_.lease(active);
		}
		Answer observe(ObserveExile sample)
		{
			return player_.observe(std::move(sample));
		}
		Answer restart(RestartExile op)
		{
			return player_.restart(op);
		}
		void request(std::uint64_t ticket, WatchExile watch)
		{
			player_.watch(ticket, watch);
		}
		Answer live(SetLiveSearches op)
		{
			return listings_.set(std::move(op));
		}
		void request(std::uint64_t ticket, WatchLiveSearches watch)
		{
			listings_.watch(ticket, watch);
		}
		void cancel(std::uint64_t id)
		{
			player_.cancel(id);
			listings_.cancel(id);
			reads_.cancel(id);
		}
		void stop(std::move_only_function<void()> drained)
		{
			listings_.stop();
			trade_.stop();
			player_.stop(std::move(drained));
		}
	};
} // namespace retinue::service
