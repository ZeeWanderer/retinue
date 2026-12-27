module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>

export module retinue.daemon.collectors_p;
import retinue.operations;
import retinue.daemon.sessions;

namespace retinue::service
{
	// The reactor owns job lifetimes. Only the current producer samples counters.
	export class CollectorWatches
	{
		using Job = CollectorReport::Job;
		using State = Job::State;
		using Ticket = std::uint64_t;
		struct Reader
		{
			Ticket credit;
			std::uint64_t due, end;
			std::optional<Job> job{};
			bool pending{}, sent{};
		};
		struct Outcome
		{
			Ticket peer;
			Job job;
		};
		using Readers = std::map<Ticket, Reader>;
		Readers readers_;
		std::deque<Outcome> history_;
		Sessions& sessions_;
		Ticket& sequence_;
		std::function<void(Ticket, Answer)> send_;
		uv_timer_t timer_{};
		Ticket flight_{};
		std::uint64_t timeout_{}, epoch_{};
		static constexpr unsigned interval = 1000, limit = 4, history_limit = 16;
		using Replies = std::vector<std::pair<Ticket, Answer>>;

		auto finish(Readers::iterator it, State state, Replies& replies, std::optional<Fault> fault = {})
		{
			auto& row = it->second;
			if (row.job)
			{
				row.job->state = state;
				history_.push_front({it->first, *row.job});
				if (history_.size() > history_limit) history_.pop_back();
			}
			if (row.credit)
			{
				if (fault) replies.emplace_back(row.credit, std::unexpected(*fault));
				else replies.emplace_back(row.credit, CollectorReport{{}, row.job});
			}
			return readers_.erase(it);
		}

		void deliver(Replies replies)
		{
			for (auto& [ticket, value] : replies) send_(ticket, std::move(value));
		}

		void arm(std::uint64_t delay)
		{
			uv_timer_start(
				&timer_, [](uv_timer_t* handle) { static_cast<CollectorWatches*>(handle->data)->pump(); }, delay, 0);
		}

		void pump()
		{
			auto now = uv_now(timer_.loop);
			Replies replies;
			if (flight_ && now >= timeout_)
			{
				sessions_.cancel(std::exchange(flight_, 0));
				for (auto it = readers_.begin(); it != readers_.end();)
					if (it->second.sent) it = finish(it, State::interrupted, replies, Fault::timeout);
					else ++it;
			}
			auto wake = flight_ ? timeout_ : UINT64_MAX;
			bool ready = false;
			for (auto it = readers_.begin(); it != readers_.end();)
			{
				auto& r = it->second;
				if (now >= r.end)
				{
					if (r.job && r.job->samples)
					{
						if (r.due < r.end) r.job->skipped += unsigned((r.end - r.due) / interval);
						if (r.pending) ++r.job->skipped;
						it = finish(it, State::completed, replies);
					}
					else it = finish(it, State::interrupted, replies, Fault::timeout);
					continue;
				}
				if (now >= r.due)
				{
					auto ticks = 1 + (now - r.due) / interval;
					bool take = r.credit && !r.pending;
					if (r.job) r.job->skipped += unsigned(ticks - unsigned(take));
					r.pending |= take;
					r.due = r.job ? r.due + ticks * interval : r.end;
				}
				wake = std::min({wake, r.end, r.due});
				ready |= r.pending && !r.sent;
				++it;
			}
			// Do not wait in the control mailbox. A new listener or completed
			// control wakes us if the producer is busy at the requested instant.
			if (ready && !flight_ && sessions_.ready(Game::warframe))
			{
				for (auto& [_, r] : readers_) r.sent = r.pending;
				timeout_ = now + 5000;
				wake = std::min(wake, timeout_);
				flight_ = ++sequence_;
				sessions_.command(flight_, {Game::warframe, Action::sample_collectors, {}});
			}
			if (wake != UINT64_MAX) arm(wake - now);
			deliver(std::move(replies));
		}

	public:
		CollectorWatches(Sessions& sessions, Ticket& sequence, std::function<void(Ticket, Answer)> send)
			: sessions_(sessions), sequence_(sequence), send_(std::move(send))
		{
		}
		bool start(uv_loop_t& loop, std::uint64_t epoch)
		{
			if (uv_timer_init(&loop, &timer_)) return false;
			timer_.data = this;
			epoch_ = epoch;
			return true;
		}
		void stop()
		{
			if (timer_.data) uv_close(reinterpret_cast<uv_handle_t*>(&timer_), nullptr);
		}
		void detach()
		{
			uv_timer_stop(&timer_);
			if (flight_) sessions_.cancel(std::exchange(flight_, 0));
			Replies replies;
			while (!readers_.empty()) finish(readers_.begin(), State::interrupted, replies, Fault::expired);
			deliver(std::move(replies));
		}
		void disconnect(Ticket peer)
		{
			auto it = readers_.find(peer);
			if (it == readers_.end()) return;
			it->second.credit = 0;
			Replies replies;
			finish(it, State::cancelled, replies);
			arm(0);
		}
		void available()
		{
			if (!readers_.empty() && !flight_) arm(0);
		}
		bool sampling(Ticket id) const
		{
			return flight_ && id == flight_;
		}
		void sampled(Answer reply)
		{
			flight_ = 0;
			auto* result = reply ? std::get_if<CommandResult>(&*reply) : nullptr;
			Replies replies;
			for (auto it = readers_.begin(); it != readers_.end();)
			{
				auto& r = it->second;
				if (!r.sent)
				{
					++it;
					continue;
				}
				if (!result || !result->sample)
				{
					it = finish(it, State::interrupted, replies, reply ? Fault::provider : reply.error());
					continue;
				}
				CollectorReport out{result->sample};
				if (r.job)
				{
					++r.job->samples;
					out.watch = r.job;
					r.pending = r.sent = false;
					replies.emplace_back(std::exchange(r.credit, 0), std::move(out));
					++it;
				}
				else
				{
					for (auto const& [_, reader] : readers_)
						if (reader.job) out.jobs.push_back(*reader.job);
					for (auto const& h : history_) out.jobs.push_back(h.job);
					replies.emplace_back(r.credit, std::move(out));
					it = readers_.erase(it);
				}
			}
			arm(0);
			deliver(std::move(replies));
		}
		void read(Ticket peer, Ticket id, ReadCollectors const& request)
		{
			using enum ReadCollectors::Action;
			auto reject = [&](Fault error)
			{
				send_(id, std::unexpected(error));
			};
			if (request.action == stop)
			{
				auto it = std::ranges::find_if(
					readers_, [&](auto const& r) { return r.second.job && r.second.job->id == request.job; });
				if (it == readers_.end()) return reject(Fault::expired);
				Replies replies;
				finish(it, State::cancelled, replies);
				replies.emplace_back(id, CollectorReport{{}, history_.front().job});
				arm(0);
				return deliver(std::move(replies));
			}
			if (request.action == next)
			{
				auto found = readers_.find(peer);
				if (found != readers_.end() && found->second.job && found->second.job->id == request.job)
				{
					if (found->second.credit) return reject(Fault::busy);
					found->second.credit = id;
					arm(0);
					return;
				}
				for (auto const& h : history_)
					if (h.peer == peer && h.job.id == request.job) return send_(id, CollectorReport{{}, h.job});
				return reject(Fault::expired);
			}
			if (!sessions_.connected(Game::warframe)) return reject(Fault::expired);
			if (readers_.contains(peer)) return reject(Fault::busy);
			auto now = uv_now(timer_.loop);
			Reader r{id, now, now + 5000};
			if (request.action == start)
			{
				if (std::ranges::count_if(readers_, [](auto const& r) { return r.second.job.has_value(); }) >= limit)
					return reject(Fault::busy);
				using namespace std::chrono;
				auto wall = std::uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
				auto duration = request.seconds * interval;
				r.end = now + duration;
				r.job = Job{std::format("{:x}-{:x}", epoch_, id), State::running, wall, wall + duration};
			}
			readers_.emplace(peer, std::move(r));
			arm(0);
		}
	};
} // namespace retinue::service
