module;
#include <algorithm>
#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.daemon.poe2.service;
import retinue.operations;

namespace retinue::service::exile
{
	using namespace poe2::state;
	using Kind = ExileEvent::Kind;
	using Value = ExileEvent::Value;

	void Player::boundary()
	{
		listings_.withdraw();
		progress_start_ = state_.cursor.revision;
		floor_ = state_.cursor.revision;
		events_.clear();
		progress_ = {};
		state_.identity.reset();
		state_.progress.reset();
		character_.clear();
		last_seen_ = 0;
	}

	void Player::lease(std::optional<GameLease> lease)
	{
		if (state_.latest) checkpoint();
		++state_.cursor.revision;
		boundary();
		state_.lease = lease;
		state_.latest.reset();
		finish_history({}, false);
		notify();
	}

	Answer Player::snapshot(WatchExile watch) const
	{
		auto out = state_;
		auto cursor = watch.applied;
		auto same = cursor.epoch == out.cursor.epoch && cursor.revision <= out.cursor.revision;
		out.gap = cursor.epoch && (!same || cursor.revision < floor_);
		if (watch.events)
			for (auto& event : events_)
				if (!same || event.revision > cursor.revision) out.events.push_back(event.data);
		return out;
	}

	void Player::watch(Ticket id, WatchExile watch)
	{
		if (watch.include_history && watch.applied == Cursor{} && !state_.lease)
		{
			readers_.emplace(id, watch.events);
			return history_work();
		}
		if (watch.applied != state_.cursor) return publish_(id, snapshot(watch));
		waiting_.emplace(id, watch);
	}

	void Player::notify()
	{
		for (auto& [id, watch] : std::exchange(waiting_, {})) publish_(id, snapshot(watch));
	}

	void Player::record(ExileEvent event)
	{
		if (events_.size() == 128)
		{
			floor_ = std::max(floor_, events_.front().revision);
			events_.pop_front();
		}
		events_.push_back({state_.cursor.revision, std::move(event)});
	}

	void Player::advance(ObserveExile const& reading, bool gap)
	{
		auto now = reading.observed_ms;
		auto* current = std::get_if<Snapshot>(&reading.reading);
		auto* prior = state_.latest ? std::get_if<Snapshot>(&state_.latest->reading) : nullptr;
		state_.progress.reset();
		if (gap || (last_seen_ && now - last_seen_ > 75000))
		{
			prior = nullptr;
			progress_start_ = state_.cursor.revision;
			progress_ = {};
			last_seen_ = 0;
			floor_ = state_.cursor.revision;
		}
		if (!current) return;
		auto& s = *current;
		auto* local = s.social && s.social->local ? &*s.social->local : nullptr;
		bool outside = outside_world(s);
		if (changed_character(character_, state_.identity, s))
		{
			boundary();
			prior = nullptr;
		}
		if (outside) listings_.withdraw();
		if (s.player && !outside) character_ = s.player->name;
		if (local && !outside) state_.identity = *local;

		auto change = [&](Kind kind, std::string const& subject, Value before, Value after)
		{
			if (before != after) record({reading.sequence, now, kind, subject, std::move(before), std::move(after)});
		};
		if (!prior || prior->scene != s.scene || prior->states != s.states)
		{
			auto scene = [](Snapshot const& value)
			{
				auto result = value.scene;
				for (auto& state : value.states) result += " " + state;
				return result;
			};
			change(Kind::scene, {}, prior ? Value{scene(*prior)} : Value{}, scene(s));
		}
		if (s.area) change(Kind::area, {}, prior && prior->area ? Value{*prior->area} : Value{}, *s.area);
		for (auto& [name, visible] : s.panels)
		{
			if (!visible) continue;
			Value old;
			if (prior)
			{
				auto it = prior->panels.find(name);
				if (it != prior->panels.end() && it->second) old = *it->second;
			}
			change(Kind::panel, name, std::move(old), *visible);
		}

		if (s.scene == "loading") progress_.loading(now);
		if (!s.player || outside) return;
		auto& player = *s.player;
		auto* old = prior && prior->player ? &*prior->player : nullptr;
		bool same_character = old && old->name == player.name && old->profession == player.profession;
		if (!same_character)
		{
			auto label = [](Character const& c)
			{
				return c.profession ? c.name + " (" + *c.profession + ")" : c.name;
			};
			change(Kind::character, player.name, old ? Value{label(*old)} : Value{}, label(player));
		}
		auto integer = [&](Kind kind, auto member)
		{
			auto value = player.*member;
			if (!value) return;
			Value before;
			if (old && (old->*member)) before = std::int64_t(*(old->*member));
			change(kind, player.name, std::move(before), std::int64_t(*value));
		};
		change(Kind::level, player.name, old ? Value{std::int64_t(old->level)} : Value{}, std::int64_t(player.level));
		integer(Kind::xp, &Character::experience);
		integer(Kind::gold, &Character::gold);
		if (s.scene != "in_game") return;
		bool consecutive = same_character && prior->scene == "in_game";
		bool died = consecutive && old->life.value_or(0) > 0 && player.life == 0;
		if (died) change(Kind::death, player.name, std::int64_t(*old->life), std::int64_t(0));
		state_.progress = progress_.advance(now, s, died);
		last_seen_ = now;

		// A missing sample, an area change or a reused entity slot cannot
		// establish a kill. Both tables have unique IDs and are sorted on decode.
		if (!consecutive || !prior->entities || !s.entities) return;
		auto& prev = *prior->entities;
		auto& next = *s.entities;
		if (prev.tree != next.tree || prev.area != next.area) return;
		auto it = prev.unique.begin();
		for (auto& row : next.unique)
		{
			if (row.life) continue;
			while (it != prev.unique.end() && it->id < row.id) ++it;
			if (it == prev.unique.end()) break;
			if (it->id == row.id && it->life > 0 && it->address == row.address && it->name == row.name)
				record({reading.sequence, now, Kind::unique_death, row.name, std::int64_t(it->life), std::int64_t(0),
					row.id, row.address, next.tree, next.area});
		}
	}

	Answer Player::restart(RestartExile op)
	{
		// Ordinary observations can arrive during confirmation. A new lease,
		// character, discontinuity or previous restart invalidates the request.
		auto seen = op.observed;
		if (!state_.lease || !state_.progress || !state_.latest || seen.epoch != state_.cursor.epoch ||
			seen.revision < progress_start_ || seen.revision > state_.cursor.revision)
			return std::unexpected(Fault::conflict);
		auto* sample = std::get_if<Snapshot>(&state_.latest->reading);
		if (!sample || !sample->player || sample->scene != "in_game") return std::unexpected(Fault::conflict);
		progress_start_ = ++state_.cursor.revision;
		progress_ = {};
		state_.progress = progress_.advance(state_.latest->observed_ms, *sample, false);
		notify();
		return Receipt{};
	}

	Answer Player::observe(ObserveExile input)
	{
		if (!state_.lease) return std::unexpected(Fault::conflict);
		bool gap = false;
		if (auto& prior = state_.latest)
		{
			if (input == *prior)
			{
				if (pending_ && save_ == Save::idle) save_ = Save::scheduled;
				return Receipt{};
			}
			if (input.sequence <= prior->sequence || input.observed_ms < prior->observed_ms)
				return std::unexpected(Fault::conflict);
			gap = input.sequence != prior->sequence + 1;
		}
		++state_.cursor.revision;
		advance(input, gap);
		state_.latest = std::move(input);
		pending_.reset();
		save_ = Save::scheduled;
		notify();
		return Receipt{};
	}
} // namespace retinue::service::exile
