module;
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <uv.h>
#include <yyjson.h>

module retinue.daemon.warframe.account.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.http;
import retinue.daemon.files;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.storage.credential;

namespace retinue::service::account
{
	namespace
	{
		using Mode = PresenceMode;
		using Phase = PresencePhase;
		using Ticket = std::uint64_t;

		char const* name(Mode mode)
		{
			switch (mode)
			{
			case Mode::automatic: return "auto";
			case Mode::online: return "online";
			case Mode::ingame: return "ingame";
			default: return "invisible";
			}
		}
		std::optional<Mode> mode(std::string_view value)
		{
			if (value == "invisible") return Mode::invisible;
			if (value == "auto") return Mode::automatic;
			if (value == "online") return Mode::online;
			if (value == "ingame") return Mode::ingame;
			return {};
		}

		struct Settings
		{
			Profile profile;
			Mode mode{};
			std::optional<Mode> previous{};
		};

		std::string message(std::uint64_t id, char const* route, char const* field, char const* value)
		{
			std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> owner(
				yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
			auto* doc = owner.get();
			auto* root = yyjson_mut_obj(doc);
			auto key = std::to_string(id);
			if (!root || !yyjson_mut_obj_add_str(doc, root, "id", key.c_str()) ||
				!yyjson_mut_obj_add_str(doc, root, "route", route))
				return {};
			auto* payload = yyjson_mut_obj_add_obj(doc, root, "payload");
			if (!payload || !yyjson_mut_obj_add_str(doc, payload, field, value)) return {};
			yyjson_mut_doc_set_root(doc, root);
			std::unique_ptr<char, decltype(&std::free)> text(yyjson_mut_write(doc, 0, nullptr), std::free);
			return text ? std::string(text.get()) : std::string{};
		}

		std::string_view field(yyjson_val* object, char const* key)
		{
			auto* v = yyjson_obj_get(object, key);
			return yyjson_is_str(v) ? std::string_view{yyjson_get_str(v), yyjson_get_len(v)} : std::string_view{};
		}
	} // namespace

	struct Presence::State
	{
		uv_loop_t& loop;
		Jobs& jobs;
		Http& http;
		Publish publish;
		Credential session;
		Credential assignment;
		std::string previous_path;
		std::string root, base, url;
		std::string token;
		MarketPresence value, delivered;
		std::map<Ticket, WatchPresence> waiting;
		bool interested{}, game{}, loading{}, dirty{}, saving{}, stopped{}, retiring{};
		std::uint64_t verify_after{};
		std::optional<Fault> failure;
		Http::Ticket socket{};
		std::uint64_t message_id{}, deadline{}, heartbeat{}, pong_deadline{}, retry_ms{1000};
		std::optional<Mode> requested;

		State(uv_loop_t& l, Jobs& j, Http& h, Publish send, Credential file, std::string path, std::string prefix,
			std::string endpoint, std::uint64_t epoch, std::string previous)
			: loop(l), jobs(j), http(h), publish(std::move(send)), session(std::move(file)),
			  assignment(path, prefix + "-presence-upgrade-owner"), previous_path(std::move(previous)),
			  root(std::move(path)), base(std::move(prefix)), url(std::move(endpoint))
		{
			value.cursor.epoch = epoch;
			delivered = value;
		}

		Credential preference(std::string const& account) const
		{
			return Credential(root, base + "-presence-" + account);
		}

		std::optional<Mode> previous_mode(std::string const& account) const
		{
			auto owner = assignment.load();
			if (!owner || (!owner->empty() && *owner != account)) return {};
			struct stat file{};
			auto raw = read_regular(previous_path, 1024, &file);
			if (raw.empty() || file.st_uid != ::geteuid() || file.st_nlink != 1 || (file.st_mode & 0077)) return {};
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(raw.data(), raw.size(), 0), yyjson_doc_free);
			auto* row = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
			if (!yyjson_is_obj(row) || yyjson_obj_size(row) != 1) return {};
			auto* value = yyjson_obj_get(row, "mode");
			if (!yyjson_is_str(value)) return {};
			return mode({yyjson_get_str(value), yyjson_get_len(value)});
		}

		void flush()
		{
			if (value != delivered)
			{
				++value.cursor.revision;
				delivered = value;
			}
			if (loading) return;
			for (auto it = waiting.begin(); it != waiting.end();)
			{
				bool same = it->second.account == value.account;
				if (!failure && same && it->second.applied == value.cursor)
				{
					++it;
					continue;
				}
				auto id = it->first;
				it = waiting.erase(it);
				if (failure) publish(id, std::unexpected(*failure));
				else if (!same) publish(id, std::unexpected(Fault::conflict));
				else publish(id, value);
			}
		}
		void changed()
		{
			if (value != delivered || failure) flush();
		}

		Mode desired() const
		{
			// A desktop lease permits editing the preference, not advertising availability.
			if (!game || retiring || token.empty()) return Mode::invisible;
			return value.mode == Mode::automatic ? Mode::ingame : value.mode;
		}

		void reset(Phase phase)
		{
			if (socket) http.cancel(std::exchange(socket, 0));
			deadline = heartbeat = pong_deadline = 0;
			requested.reset();
			retiring = false;
			value.status.reset();
			value.phase = phase;
		}

		void retry()
		{
			reset(Phase::idle);
			if (desired() != Mode::invisible)
			{
				value.phase = Phase::retry;
				deadline = uv_now(&loop) + retry_ms;
				retry_ms = std::min<std::uint64_t>(60000, retry_ms * 2);
			}
		}

		void request_status()
		{
			// An old status notification can arrive while the visible command is
			// outstanding. Withdraw only after that command has been acknowledged.
			if (requested) return;
			auto target = desired();
			if (value.status == target)
			{
				if (target == Mode::invisible) reset(Phase::idle);
				else
				{
					value.phase = Phase::ready;
					retry_ms = 1000;
					deadline = 0;
				}
				return;
			}
			auto frame = message(++message_id, "@wfm|cmd/status/set", "status", name(target));
			if (!http.transmit(socket, std::move(frame))) return retry();
			requested = target;
			value.phase = Phase::syncing;
			deadline = uv_now(&loop) + 10000;
		}

		void route(std::string_view text)
		{
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(text.data(), text.size(), 0), yyjson_doc_free);
			auto* packet = yyjson_doc_get_root(doc.get());
			auto path = field(packet, "route");
			if (path == "@wfm|cmd/auth/signIn:error" || path == "@wfm|cmd/status/set:error" ||
				path == "@wfm|protect/error")
				return reset(desired() == Mode::invisible ? Phase::idle : Phase::denied);
			if (value.phase == Phase::authenticating && path == "@wfm|cmd/auth/signIn:ok")
			{
				value.phase = Phase::syncing;
				deadline = uv_now(&loop) + 10000;
			}
			else if ((value.phase == Phase::syncing || value.phase == Phase::ready) &&
					 (path == "@wfm|event/status/set" || path == "@wfm|cmd/status/set:ok"))
			{
				auto status = mode(field(yyjson_obj_get(packet, "payload"), "status"));
				if (!status || *status == Mode::automatic) return retry();
				if (requested && *requested == *status) requested.reset();
				if (!retiring || *status == Mode::invisible) value.status = status;
				request_status();
			}
		}

		void event(Http::Event event, std::string_view text)
		{
			auto now = uv_now(&loop);
			if (event == Http::Event::closed)
			{
				socket = 0;
				retry();
			}
			else if (event == Http::Event::opened)
			{
				auto frame = message(++message_id, "@wfm|cmd/auth/signIn", "token", token.c_str());
				if (!http.transmit(socket, std::move(frame))) retry();
				else
				{
					value.phase = Phase::authenticating;
					heartbeat = now + 30000;
					deadline = now + 10000;
				}
			}
			else if (event == Http::Event::text) route(text);
			else if (event == Http::Event::pong)
			{
				heartbeat = now + 30000;
				pong_deadline = 0;
			}
			changed();
		}

		void apply()
		{
			if (stopped) return;
			if (value.phase == Phase::ready) request_status();
			else if (desired() == Mode::invisible)
			{
				if (value.phase != Phase::syncing) reset(Phase::idle);
			}
			else if (value.phase == Phase::idle)
			{
				socket = http.connect(
					url, "wfm", [this](Http::Event event, std::string_view text) { this->event(event, text); });
				if (!socket) retry();
				else
				{
					value.phase = Phase::connecting;
					deadline = uv_now(&loop) + 12000;
				}
			}
			changed();
		}

		void revoke()
		{
			token.clear();
			retiring = socket && (value.phase == Phase::ready || value.phase == Phase::syncing);
			if (retiring) value.status.reset();
			apply();
		}

		void loaded(Result<Settings> data)
		{
			loading = false;
			if (!interested || stopped) return;
			if (dirty) return load();
			failure = data ? data->profile.fault : std::optional{Fault::storage};
			if (failure)
			{
				revoke();
				value.account.clear();
				value.previous_mode.reset();
				flush();
				return;
			}
			auto& user = data->profile;
			if (user.account != value.account)
			{
				revoke();
				value.account = std::move(user.account);
				verify_after = 0;
				retry_ms = 1000;
			}
			value.mode = data->mode;
			value.previous_mode = data->previous;
			apply();
			// A subscriber can arrive during a reload with an older cursor
			// even when the loaded preference is identical.
			flush();
		}

		void load()
		{
			if (!interested || stopped) return;
			if (loading || saving)
			{
				dirty = true;
				return;
			}
			dirty = false;
			loading = true;
			compute::Graph graph;
			auto settings = graph.blocking(
				[this](std::stop_token)
				{
					Settings out{stored(session)};
					if (out.profile.fault || out.profile.token.empty()) return out;
					out.profile.token.clear();
					auto raw = preference(out.profile.account).load();
					if (!raw) out.profile.fault = Fault::storage;
					else if (!raw->empty())
					{
						auto parsed = mode(*raw);
						if (parsed) out.mode = *parsed;
						else out.profile.fault = Fault::storage;
					}
					else out.previous = previous_mode(out.profile.account);
					return out;
				});
			auto job = jobs.submit(std::move(graph), settings, [this](Result<Settings> s) { loaded(std::move(s)); });
			if (!job) loaded(std::unexpected(job.error()));
		}
	};

	Presence::Presence(uv_loop_t& loop, Jobs& jobs, Http& http, Publish send, Credential file, std::string root,
		std::string name, std::string url, std::uint64_t epoch, std::string previous)
		: state_(std::make_unique<State>(loop, jobs, http, std::move(send), std::move(file), std::move(root),
			  std::move(name), std::move(url), epoch, std::move(previous)))
	{
	}
	Presence::~Presence() = default;

	void Presence::demand(bool desktop, bool game)
	{
		auto& s = *state_;
		auto prior = std::exchange(s.interested, desktop || game);
		bool changed = std::exchange(s.game, game) != game;
		if (changed)
		{
			s.verify_after = 0;
			if (!game) s.revoke();
		}
		if (!s.interested)
		{
			s.value.account.clear();
			s.value.mode = Mode::invisible;
			s.value.previous_mode.reset();
			s.changed();
		}
		else if (!prior || (changed && s.failure)) s.load();
		else s.apply();
	}

	void Presence::checked(Profile const* verified, bool reload)
	{
		auto& s = *state_;
		if (s.stopped) return;
		// Only /me can grant a socket credential, never the on-disk account ID.
		// Keep any old socket alive just long enough to finish withdrawing.
		if (!verified || verified->account != s.value.account)
		{
			if (!verified && !reload && !s.value.account.empty() && !s.failure) s.failure = Fault::conflict;
			s.revoke();
			s.verify_after = verified || reload ? 0 : uv_now(&s.loop) + 15000;
		}
		else if (s.game && !s.retiring)
		{
			s.token = verified->token;
			s.verify_after = 0;
			s.apply();
		}
		if (reload || (verified && (s.failure || verified->account != s.value.account))) s.load();
	}

	bool Presence::needs_verification() const
	{
		auto& s = *state_;
		return s.game && !s.loading && !s.saving && s.failure != Fault::storage && !s.retiring &&
		       !s.value.account.empty() && s.value.mode != Mode::invisible && s.token.empty() &&
		       uv_now(&s.loop) >= s.verify_after;
	}

	void Presence::cancel(Ticket id)
	{
		state_->waiting.erase(id);
	}
	bool Presence::idle() const
	{
		return !state_->saving && (state_->interested || !state_->retiring);
	}

	void Presence::watch(Ticket id, WatchPresence watch)
	{
		auto& s = *state_;
		if (!s.loading)
		{
			if (s.failure) return s.publish(id, std::unexpected(*s.failure));
			if (s.value.account != watch.account) return s.publish(id, std::unexpected(Fault::conflict));
			if (watch.applied != s.value.cursor) return s.publish(id, s.value);
		}
		s.waiting.emplace(id, std::move(watch));
	}

	void Presence::set(Ticket id, SetPresence set)
	{
		auto& s = *state_;
		if (s.saving || s.loading) return s.publish(id, std::unexpected(Fault::busy));
		if (s.failure) return s.publish(id, std::unexpected(*s.failure));
		if (set.expected != s.value.cursor || set.account != s.value.account)
			return s.publish(id, std::unexpected(Fault::conflict));
		s.saving = true;
		compute::Graph graph;
		auto out = graph.blocking(
			[file = s.preference(set.account), choice = set.mode, owner = s.assignment, account = set.account,
				offered = s.value.previous_mode.has_value()](std::stop_token)
			{
				// Claim before publishing the account choice. A partial write
				// leaves only this account eligible to retry, never visible.
				if (offered && !owner.replace(account)) return false;
				return bool(file.replace(name(choice)));
			});
		auto publish = [&s, id, set](Result<bool> saved)
		{
			s.saving = false;
			if (s.stopped) return;
			if (!saved || !*saved) s.publish(id, std::unexpected(Fault::storage));
			else if (s.value.account != set.account) s.publish(id, std::unexpected(Fault::conflict));
			else
			{
				s.value.mode = set.mode;
				s.verify_after = 0;
				s.value.previous_mode.reset();
				if (s.value.phase == Phase::denied) s.reset(Phase::idle);
				s.apply();
				s.publish(id, s.value);
			}
			if (s.dirty) s.load();
		};
		auto job = s.jobs.submit(std::move(graph), out, publish);
		if (!job) publish(std::unexpected(job.error()));
	}

	void Presence::tick()
	{
		auto& s = *state_;
		auto now = uv_now(&s.loop);
		if (s.deadline && now >= s.deadline)
		{
			if (s.value.phase == Phase::retry)
			{
				s.reset(Phase::idle);
				s.apply();
			}
			else if (s.value.phase == Phase::syncing && !s.requested && !s.value.status) s.request_status();
			else s.retry();
		}
		if (s.pong_deadline && now >= s.pong_deadline) s.retry();
		if (s.socket && s.heartbeat && now >= s.heartbeat)
		{
			if (!s.http.transmit(s.socket, "retinue", true)) s.retry();
			else
			{
				s.heartbeat = 0;
				s.pong_deadline = now + 10000;
			}
		}
		s.changed();
	}

	void Presence::stop()
	{
		auto& s = *state_;
		s.stopped = true;
		s.waiting.clear();
		s.reset(Phase::idle);
	}
} // namespace retinue::service::account
