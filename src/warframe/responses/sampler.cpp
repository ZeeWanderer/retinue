module;

#include <algorithm>
#include <chrono>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <pthread.h>
#include <string>
#include <utility>

module retinue.warframe.responses;

namespace retinue::warframe::responses
{
	using namespace std::chrono;

	void Timing::add(Clock::duration elapsed)
	{
		auto us = std::uint64_t(duration_cast<microseconds>(elapsed).count());
		++count;
		total_us += us;
		max_us = std::max(max_us, us);
	}

	struct Feed::State
	{
		session::Loaded game;
		Reader reader;
		Mode mode;
		session::Inbox<Sample> inbox;
		session::Wake stop;
		pthread_t worker{};
		bool joined{};
		std::mutex lock;
		Statistics stats;

		State(session::Loaded const& game, layout::Http layout, Mode mode, session::Wake ready, session::Wake stop)
			: game(game), reader(game.base, layout), mode(mode), inbox(std::move(ready), 16, 16u << 20),
			  stop(std::move(stop))
		{
		}

		Status sample()
		{
			session::Poll wait;
			auto cancel = wait.add(stop.fd());
			std::optional<session::Observation> memory;
			std::optional<Clock::time_point> prior;
			Clock::time_point refresh{};
			std::uint64_t sequence{};
			while (true)
			{
				auto start = Clock::now();
				// Mappings can appear after login. Avoid parsing /proc maps on
				// every tick, but never follow a restarted process.
				if (!memory || start >= refresh)
				{
					auto current = session::Observation::live(game, {10s, 8ull << 30, 0});
					if (!current) return std::unexpected(current.error());
					memory.emplace(std::move(*current));
					refresh = start + 3s;
				}
				auto change = reader.poll(*memory);
				auto now = Clock::now();
				bool send = change && *change && (mode == Mode::inventory ? (**change).inventory : prior.has_value());
				if (send && !memory->current()) return fail(Errc::invalid, "game changed during response read");
				{
					std::lock_guard guard(lock);
					if (prior) stats.interval.add(start - *prior);
					if (!change)
					{
						++stats.read_errors;
						stats.last_error = change.error();
					}
					if (send)
					{
						++stats.candidates;
						stats.candidate_bytes += (**change).bytes->size();
					}
					stats.work.add(now - start);
				}
				if (!prior) inbox.connected();
				prior = start;
				if (send)
				{
					auto bytes = (**change).bytes->size();
					inbox.push(Sample{game.process, std::move(**change), now, system_clock::now(), ++sequence},
						bytes + sizeof(Sample));
				}
				if (auto result = wait.wait(Clock::now() + cadence); !result) return result;
				if (wait.readable(cancel)) return {};
			}
		}

		static void* run(void* context)
		{
			auto& self = *static_cast<State*>(context);
			auto result = self.sample();
			if (!result) self.inbox.fail(result.error());
			return nullptr;
		}
	};

	Result<std::unique_ptr<Feed>> Feed::start(session::Loaded const& game, layout::Http layout, Mode mode)
	{
		auto ready = session::Wake::open(), stop = session::Wake::open();
		if (!ready) return std::unexpected(ready.error());
		if (!stop) return std::unexpected(stop.error());
		auto state = std::make_unique<State>(game, layout, mode, std::move(*ready), std::move(*stop));
		if (int rc = ::pthread_create(&state->worker, nullptr, State::run, state.get()))
			return fail(Errc::io, "start Warframe response feed", rc);
		return std::unique_ptr<Feed>(new Feed(std::move(state)));
	}

	Feed::Feed(std::unique_ptr<State> state) : state_(std::move(state)) {}
	Feed::~Feed()
	{
		stop();
	}

	void Feed::stop()
	{
		if (state_->joined) return;
		(void)state_->stop.notify();
		::pthread_join(state_->worker, nullptr);
		state_->joined = true;
	}

	int Feed::fd() const
	{
		return state_->inbox.fd();
	}
	Result<std::optional<Clock::time_point>> Feed::started() const
	{
		return state_->inbox.started();
	}
	Result<std::optional<Sample>> Feed::next()
	{
		return state_->inbox.next();
	}

	Statistics Feed::statistics() const
	{
		std::lock_guard guard(state_->lock);
		auto result = state_->stats;
		result.queue = state_->inbox.stats();
		return result;
	}
} // namespace retinue::warframe::responses
