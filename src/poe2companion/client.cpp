module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.poe2.companion.client;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		using Snapshot = poe2::state::Snapshot;

		std::vector<service::Check> evidence(service::ObserveExile const& sample)
		{
			auto* data = std::get_if<Snapshot>(&sample.reading);
			std::vector<service::Check> checks;
			checks.emplace_back("game_state", bool(data), data ? std::string{} : std::get<std::string>(sample.reading));
			auto check = [&](char const* name, bool present)
			{
				if (data)
				{
					auto it = std::ranges::find(data->issues, name, &poe2::state::Issue::field);
					if (it != data->issues.end())
					{
						checks.emplace_back(name, false, it->reason);
						return;
					}
				}
				checks.emplace_back(name, present ? std::optional(true) : std::nullopt, std::string{});
			};
			check("player", data && data->player);
			check("area", data && data->area);
			check("experience", data && data->player && data->player->experience);
			check("gold", data && data->player && data->player->gold);
			check("panels", data && !data->panels.empty());
			check("social", data && data->social);
			check("entities", data && data->entities);
			return checks;
		}

	} // namespace

	void Client::clear_registration()
	{
		restart_.reset();
		restarted_.reset();
		alerts_.cancel();
		wanted_.clear();
		active_.clear();
		registered_.reset();
		register_after_ = {};
		alerts_after_ = {};
		live_ = {};
		dirty_ = true;
	}

	void Client::observe(Sample sample, std::uint64_t timestamp)
	{
		auto process = sample.game ? std::optional{sample.game->process} : std::nullopt;
		if (process != process_)
		{
			link_.bind(process);
			sending_ = Sending::observation;
			process_ = process;
			log_.bind(sample.game);
			log_state_ = LogState::inactive;
			log_error_.clear();
			latest_.reset();
			character_.clear();
			identity_.reset();
			first_sequence_ = 1;
			pending_.clear();
			session_.reset();
			progress_.cancel();
			clear_registration();
			checks_.clear();
			++scope_;
			++revision_;
		}
		if (!process) return;
		service::ObserveExile next{latest_ ? latest_->sequence + 1 : 1,
			std::max(timestamp, latest_ ? latest_->observed_ms : std::uint64_t{}), {}};
		if (sample.reading) next.reading = std::move(*sample.reading);
		else next.reading = std::string(sample.reading.error().operation);
		if (latest_ && latest_->reading == next.reading && next.observed_ms - latest_->observed_ms < 30000) return;
		next.process.emplace(unsigned(process->pid), process->started, sample.game->path, sample.game->base);
		if (auto* after = std::get_if<Snapshot>(&next.reading))
		{
			if (changed_character(character_, identity_, *after))
			{
				log_.bind(sample.game);
				log_state_ = LogState::inactive;
				log_error_.clear();
				first_sequence_ = next.sequence;
				character_.clear();
				identity_.reset();
				clear_registration();
				session_.reset();
				progress_.cancel();
				++scope_;
				++revision_;
			}
			if (!outside_world(*after))
			{
				if (after->player) character_ = after->player->name;
				if (after->social && after->social->local) identity_ = after->social->local;
			}
		}
		auto checks = evidence(next);
		if (checks != checks_)
		{
			checks_ = std::move(checks);
			dirty_ = true;
		}
		latest_ = std::move(next);
	}

	std::optional<PlayerPosition> Client::position() const
	{
		if (!process_ || (character_.empty() && !identity_)) return {};
		return PlayerPosition{*process_, character_, identity_, log_.position()};
	}

	Match Client::resume(PlayerPosition const& saved)
	{
		if (!process_) return Match::waiting;
		if (*process_ != saved.process) return Match::changed;
		auto* current = latest_ ? std::get_if<Snapshot>(&latest_->reading) : nullptr;
		if (!current) return Match::waiting;
		if (changed_character(saved.character, saved.identity, *current)) return Match::changed;
		if ((!saved.character.empty() && !current->player) ||
			(saved.identity && (!current->social || !current->social->local)))
			return Match::waiting;
		if (saved.log) log_.resume(*saved.log);
		return Match::same;
	}

	std::optional<Changes> Client::follow(compute::Executor& pool, Time now, Monitor want)
	{
		auto batch = log_.advance(pool, now, want);
		auto next = LogState::inactive;
		std::string_view error;
		if (process_ && want != Monitor{})
		{
			if (!batch)
			{
				next = LogState::unreadable;
				error = batch.error().operation;
			}
			else if (*batch) next = (**batch).missing ? LogState::missing : LogState::listening;
			else if (log_state_ != LogState::inactive) return {};
			else next = LogState::waiting;
		}
		if (log_state_ != next || log_error_ != error)
		{
			log_state_ = next;
			log_error_ = error;
			dirty_ = true;
		}
		// A broken optional log invalidates log-derived state, not the game overlay.
		if (!batch) return Changes{.missing = true, .entries = {}};
		return std::move(*batch);
	}

	void Client::connected()
	{
		sending_ = Sending::observation;
		sent_ = 0;
		progress_.cancel();
		alerts_.cancel();
		live_ = {};
		session_.reset();
		active_.clear();
		registered_.reset();
		poll_after_ = alerts_after_ = register_after_ = {};
		dirty_ = true;
		++revision_;
	}

	service::CommandResult Client::apply(service::Dispatch const& job, Time)
	{
		using enum service::Action;
		switch (job.command.action)
		{
		case overlay_show: visibility_.overlay = true; break;
		case overlay_hide: visibility_.overlay = false; break;
		case hud_show: visibility_.hud = true; break;
		case hud_hide: visibility_.hud = false; break;
		case refresh_status: break;
		default: return {job.ticket, false, "not a Path of Exile command"};
		}
		++revision_;
		return {job.ticket, true, {}};
	}

	std::vector<service::Check> Client::checks() const
	{
		auto result = checks_;
		switch (log_state_)
		{
		case LogState::inactive: break;
		case LogState::waiting: result.emplace_back("client_log", std::nullopt, "waiting for first read"); break;
		case LogState::listening: result.emplace_back("client_log", true, ""); break;
		case LogState::missing:
			result.emplace_back("client_log", std::nullopt, "waiting for Client.txt or KakaoClient.txt");
			break;
		case LogState::unreadable: result.emplace_back("client_log", false, log_error_); break;
		}
		result.emplace_back(
			"live_search", registered_, registered_ && !*registered_ ? "listing bridge unavailable" : "");
		return result;
	}

	std::optional<service::ReportHealth> Client::health(bool force)
	{
		if (!force && !dirty_) return {};
		dirty_ = false;
		return service::ReportHealth{RETINUE_VERSION, visibility_.overlay, visibility_.hud, checks()};
	}

	bool Client::restart(service::Cursor seen)
	{
		if (!online() || !session_ || !session_->progress || restart_ || sending_ == Sending::restart ||
			seen.epoch != session_->cursor.epoch)
			return false;
		restart_ = seen;
		restart_scope_ = scope_;
		return true;
	}

	std::optional<bool> Client::take_restart()
	{
		return std::exchange(restarted_, {});
	}

	std::optional<service::Operation> Client::next()
	{
		if (restart_)
		{
			sending_ = Sending::restart;
			return service::RestartExile{*std::exchange(restart_, {})};
		}
		if (latest_ && latest_->sequence != sent_)
		{
			sending_ = Sending::observation;
			sent_ = latest_->sequence;
			return *latest_;
		}
		if (active_ != wanted_ && now_ >= register_after_)
		{
			sending_ = Sending::registrations;
			pending_ = wanted_;
			return service::SetLiveSearches{pending_};
		}
		return {};
	}

	bool Client::accept(service::Answer const& result)
	{
		auto sent = std::exchange(sending_, Sending::observation);
		if (sent == Sending::restart)
		{
			if (restart_scope_ == scope_) restarted_ = result && std::holds_alternative<service::Receipt>(*result);
			return true;
		}
		if (sent == Sending::observation) return result && std::holds_alternative<service::Receipt>(*result);
		if (!result)
		{
			if (result.error() != service::Fault::busy && result.error() != service::Fault::provider) return false;
			// The failed request may belong to a subscription already replaced or stopped.
			// Its error and retry deadline must not follow the new selection.
			if (pending_ != wanted_) return true;
			if (registered_ != false) dirty_ = true;
			registered_ = false;
			register_after_ = now_ + 5s;
			return true;
		}
		auto* status = std::get_if<service::LiveSearches>(&*result);
		if (!status) return false;
		active_ = std::move(pending_);
		alerts_.cancel();
		// The daemon still applied the old set. Reconcile against it, but never
		// publish its cursor or claim success for a different set of interests.
		if (active_ == wanted_ && !active_.empty())
		{
			live_ = *status;
			registered_ = true;
		}
		else
		{
			live_ = {};
			registered_.reset();
		}
		dirty_ = true;
		++revision_;
		return true;
	}

	void Client::subscribe(std::vector<std::string> const& interest)
	{
		if (interest == wanted_) return;
		alerts_.cancel();
		wanted_ = interest;
		registered_.reset();
		if (!wanted_.empty() && wanted_ == active_) registered_ = true;
		dirty_ = true;
		register_after_ = {};
		alerts_after_ = {};
		live_ = {};
	}

	void Client::read_session()
	{
		if (progress_.pending())
		{
			auto reply = progress_.take(now_);
			if (reply && !*reply) return;
			auto* update = reply && **reply ? std::get_if<service::ExileSession>(&***reply) : nullptr;
			auto& lease = *link_.lease();
			if (update && update->latest && update->latest->sequence >= first_sequence_ && update->lease &&
				update->lease->epoch == lease.epoch && update->lease->lease == lease.lease)
			{
				session_ = std::move(*update);
				++revision_;
			}
			else poll_after_ = now_ + 500ms;
		}
		if (now_ >= poll_after_ &&
			!progress_.start(service::WatchExile{session_ ? session_->cursor : service::Cursor{}, true}, now_ + 2min))
			poll_after_ = now_ + 500ms;
	}

	void Client::read_alerts()
	{
		if (active_.empty() || active_ != wanted_) return;
		if (alerts_.pending())
		{
			auto reply = alerts_.take(now_);
			if (reply && !*reply) return;
			auto* update = reply && **reply ? std::get_if<service::LiveSearches>(&***reply) : nullptr;
			if (update)
			{
				live_ = std::move(*update);
				++revision_;
				if (!live_.active)
				{
					active_.clear();
					registered_.reset();
					dirty_ = true;
					register_after_ = now_ + 250ms;
					return;
				}
			}
			else alerts_after_ = now_ + 500ms;
		}
		if (now_ >= alerts_after_ && !alerts_.start(service::WatchLiveSearches{live_.cursor}, now_ + 2min))
			alerts_after_ = now_ + 500ms;
	}

	void Client::advance(Time now, session::Poll const& previous)
	{
		now_ = now;
		auto online = link_.connected();
		link_.advance(now, previous, *this);
		if (!link_.connected())
		{
			if (online)
			{
				session_.reset();
				// A lost receipt is ambiguous. Never retry a destructive command on reconnect.
				if (restart_ || sending_ == Sending::restart)
				{
					if (restart_scope_ == scope_) restarted_ = false;
					restart_.reset();
					sending_ = Sending::observation;
				}
				progress_.cancel();
				alerts_.cancel();
				++revision_;
			}
			return;
		}
		read_session();
		read_alerts();
	}

	void Client::watch(session::Poll& poll, std::optional<Time>& until)
	{
		log_.watch(poll, until);
		link_.watch(poll, until);
		if (!online()) return;
		auto wake = [&](Time due)
		{
			if (!until || due < *until) until = due;
		};
		if ((restart_ || dirty_) && link_.ready()) wake(now_);
		if (progress_.pending()) progress_.watch(poll, until);
		else wake(poll_after_);
		if (active_ != wanted_)
		{
			if (link_.ready()) wake(std::max(register_after_, now_));
		}
		else if (!active_.empty())
		{
			if (alerts_.pending()) alerts_.watch(poll, until);
			else wake(alerts_after_);
		}
	}
} // namespace retinue::poe2::companion
