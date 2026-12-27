module;
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <uv.h>

module retinue.daemon.warframe.account.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.http;
import retinue.daemon.storage.credential;
import retinue.daemon.storage.store;
import retinue.daemon.storage.writes;

namespace retinue::service::account
{
	Profile stored(Credential const& file)
	{
		Profile prior;
		auto bytes = file.load();
		if (!bytes) prior.fault = Fault::storage;
		else if (!bytes->empty())
		{
			auto split = bytes->find('\n');
			if (split == std::string::npos) prior.fault = Fault::storage;
			else
			{
				prior.account = bytes->substr(0, split);
				prior.token = bytes->substr(split + 1);
				if (!valid_token(prior.token) || !market_id(prior.account)) prior.fault = Fault::storage;
			}
		}
		return prior;
	}
	bool remember(Credential const& file, std::string const& owner, std::string const& token)
	{
		return token.empty() ? bool(file.replace({})) :
		                       market_id(owner) && valid_token(token) && bool(file.replace(owner + "\n" + token));
	}
} // namespace retinue::service::account

namespace retinue::service
{
	namespace
	{
		using Ticket = std::uint64_t;
		using Method = PrivateCall::Method;
		using account::Profile;
		using account::Snapshot;
		using Pin = std::shared_ptr<Snapshot>;

		struct Endpoint
		{
			std::string origin = "https://api.warframe.market";
			std::string socket = "wss://ws.warframe.market/socket";
			std::string file = "market-session";
			std::string scope = "warframe.market:";
		};

		Endpoint endpoint(bool managed)
		{
			// A private fixture cannot borrow the public feed override, production
			// credentials, or production receipts, even in a direct launch.
			auto* test = managed ? nullptr : std::getenv("RETINUE_TEST_MARKET_PORT");
			if (!test) return {};
			std::string_view name = test;
			unsigned port{};
			auto [end, ec] = std::from_chars(name.data(), name.data() + name.size(), port);
			if (ec != std::errc{} || end != name.data() + name.size() || !port || port > 65535)
				return {"", "", "invalid-fixture", "disabled:"};
			auto host = "127.0.0.1:" + std::to_string(port);
			return {"http://" + host, "ws://" + host + "/socket", "fixture-" + std::to_string(port),
				"fixture:" + std::to_string(port) + ":"};
		}

		struct Checked
		{
			Pin snapshot;
			std::optional<account::Plan> plan;
			bool rotated, had_session, verified;
		};
		using Issue = MarketAccount::Issue;
	} // namespace

	// One private stream per provider account. Refresh, token rotation, edit
	// preflight and settlement stay ordered even when the requester disconnects.
	struct MarketAccounts::State
	{
		Jobs& jobs;
		Http& http;
		Writes& writes;
		Publish publish;
		Endpoint remote;
		Credential secret;
		account::Presence presence;
		Ticket active{};
		bool stopping{}, verifying{};
		Cursor cursor;
		std::string owner, observed, unresolved;
		Issue last_issue{};

		State(uv_loop_t& loop, Jobs& j, Http& h, Writes& w, std::string const& path, bool managed, std::uint64_t epoch,
			Publish send, std::string previous)
			: jobs(j), http(h), writes(w), publish(std::move(send)), remote(endpoint(managed)),
			  secret(path, remote.file),
			  presence(loop, j, h, publish, secret, path, remote.file, remote.socket, epoch, std::move(previous)),
			  cursor{epoch, 0}
		{
		}

		void finish(Answer result)
		{
			auto ticket = std::exchange(active, 0);
			if (ticket && !stopping) publish(ticket, std::move(result));
		}

		void present(Snapshot& data, std::string pending)
		{
			if (!cursor.revision || observed != data.exact || owner != data.profile.account || unresolved != pending ||
				last_issue != data.profile.issue)
				++cursor.revision;
			last_issue = data.profile.issue;
			observed = std::move(data.exact);
			owner = std::move(data.profile.account);
			unresolved = std::move(pending);
			finish(MarketAccount{
				cursor, owner, std::move(data.profile.name), std::move(data.rows), unresolved, last_issue});
		}

		void reconcile(Pin snapshot)
		{
			if (snapshot->profile.account.empty()) return present(*snapshot, {});
			auto scope = remote.scope + snapshot->profile.account;
			writes.accept([scope, exact = snapshot->exact, anonymous = snapshot->anonymous](Store& store)
				{ return store.reconcile(scope, exact, anonymous); },
				[this, snapshot](Answer result)
				{
					if (!result) return finish(std::move(result));
					auto* effect = std::get_if<EffectReceipt>(&*result);
					present(
						*snapshot, effect && effect->state == EffectState::unknown ? effect->identity : std::string{});
				});
		}

		void network(PrivateCall call, compute::Completion<HttpResponse> done)
		{
			if (stopping) return done(HttpResponse{});
			http.send(std::move(call),
				[done = std::move(done)](HttpResponse response) mutable { done(std::move(response)); });
		}

		void issue(EffectIntent intent, account::Plan plan, std::string token)
		{
			if (stopping) return;
			++cursor.revision;
			observed.clear();
			unresolved = intent.identity;
			compute::Graph graph;
			auto reply = jobs.reactor<HttpResponse>(graph,
				[this, call = account::action(remote.origin, token, plan.method, plan.path, std::move(plan.body))](
					auto done) mutable { network(std::move(call), std::move(done)); });
			auto state =
				graph.produce([](compute::Team&, HttpResponse const& r) { return account::outcome(r); }, reply);
			auto rotated = graph.blocking(
				[file = secret, user = owner](std::stop_token, HttpResponse const& r)
				{
					if (r.status == 401 || r.status == 403) return bool(file.replace({}));
					auto replacement = account::rotation(r);
					return replacement.empty() || account::remember(file, user, replacement);
				},
				reply);
			struct Settlement
			{
				EffectState state;
				bool persisted, expired, rotated;
			};
			auto out = graph.produce(
				[](compute::Team&, EffectState state, bool persisted, HttpResponse const& response)
				{
					return Settlement{state, persisted, response.status == 401 || response.status == 403,
						!account::rotation(response).empty()};
				},
				state, rotated, reply);
			auto job = jobs.submit(std::move(graph), out,
				[this, intent](Result<Settlement> result)
				{
					if (stopping) return;
					auto [state, persisted, expired, rotated] =
						result.value_or(Settlement{EffectState::unknown, true, false, false});
					if (expired && persisted) last_issue = Issue::expired;
					if (expired || rotated) presence.checked(nullptr, true);
					writes.accept([intent, state](Store& db)
						{ return db.settle(intent.scope, intent.identity, state); },
						[this, persisted](Answer receipt)
						{
							// Never lose the durable effect state when storing a rotated
							// session fails. The client can look up the original ID.
							if (!persisted) return finish(std::unexpected(Fault::storage));
							finish(std::move(receipt));
						});
				});
			if (!job) finish(EffectReceipt{intent.identity, EffectState::unknown});
		}

		void reserve(Checked const& input, EditOrders const& edit)
		{
			auto& current = *input.snapshot;
			if (edit.expected != cursor || owner != edit.account || current.profile.account != owner ||
				observed.empty() || observed != current.exact || !unresolved.empty())
				return finish(std::unexpected(Fault::conflict));
			if (!input.plan) return finish(std::unexpected(Fault::invalid));
			EffectIntent intent{remote.scope + owner, edit.identity, account::fingerprint(edit), input.plan->desired};
			writes.accept([intent](Store& db) { return db.reserve(intent); },
				[this, intent, plan = *input.plan, token = current.profile.token](Answer result) mutable
				{
					if (!result || !std::holds_alternative<Receipt>(*result)) return finish(std::move(result));
					issue(std::move(intent), std::move(plan), std::move(token));
				});
		}

		auto get(compute::Graph& graph, compute::Product<Profile> profile, std::string path)
		{
			return jobs.reactor<HttpResponse>(
				graph,
				[this, path = std::move(path)](auto done, Profile const& user)
				{
					if (user.fault || user.token.empty()) return done(HttpResponse{});
					network(account::action(remote.origin, user.token, Method::get, path), std::move(done));
				},
				profile);
		}

		void refresh(
			std::optional<LoginMarket> login = {}, std::optional<EditOrders> edit = {}, bool identity_only = false)
		{
			verifying = identity_only;
			compute::Graph graph;
			auto previous = graph.blocking([file = secret](std::stop_token) { return account::stored(file); });
			auto authenticated = previous;
			if (login)
			{
				auto raw = jobs.reactor<HttpResponse>(
					graph,
					[this, credentials = std::move(*login)](auto done, Profile const& prior)
					{
						if (prior.fault || !prior.token.empty()) return done(HttpResponse{});
						auto json = account::login(credentials);
						if (!json) return done(HttpResponse{});
						network(account::action(remote.origin, {}, Method::post, "/v1/auth/signin", std::move(json)),
							std::move(done));
					},
					previous);
				authenticated = graph.produce(
					[](compute::Team&, Profile prior, HttpResponse const& r)
					{
						if (!prior.token.empty()) prior.fault = Fault::conflict;
						return prior.fault ? prior : account::authenticate(r);
					},
					previous, raw);
			}
			auto me = get(graph, authenticated, "/v2/me");
			auto profile = graph.produce([](compute::Team&, Profile const& user, HttpResponse const& reply)
				{ return account::profile(user, reply); }, authenticated, me);
			// A game-only lease uses the same serialized credential check and rotation
			// as a desktop read, but never requests the user's orders.
			auto snapshot = [&]
			{
				if (identity_only)
					return graph.produce(
						[](compute::Team&, Profile const& user)
						{
							auto result = std::make_shared<Snapshot>();
							result->profile = user;
							return result;
						},
						profile);
				auto rows = get(graph, profile, "/v2/orders/my");
				return graph.produce([](compute::Team&, Profile const& user, HttpResponse const& reply)
					{ return std::make_shared<Snapshot>(account::orders(user, reply)); }, profile, rows);
			}();
			auto persisted = graph.blocking(
				[file = secret](std::stop_token, Profile const& prior, Profile const& identity, Pin const& input)
				{
					if (identity.fault) return true;
					auto& next = input->profile;
					if (next.fault && (prior.token.empty() || next.token.empty() || prior.account != next.account))
						return true;
					return next.token == prior.token || account::remember(file, next.account, next.token);
				},
				previous, profile, snapshot);
			auto out = graph.produce(
				[edit](compute::Team&, Pin const& input, bool saved, Profile const& prior, Profile const& identity)
				{
					if (!saved) input->profile.fault = Fault::storage;
					return Checked{input,
						edit && !input->profile.fault && !input->profile.token.empty() ?
							account::prepare(*edit, *input) :
							std::nullopt,
						saved && !identity.fault && input->profile.token != prior.token, !prior.token.empty(),
						saved && !identity.fault && !input->profile.token.empty()};
				},
				snapshot, persisted, previous, profile);
			auto job = jobs.submit(std::move(graph), out,
				[this, edit = std::move(edit)](Result<Checked> result)
				{
					if (stopping) return;
					auto identity_only = std::exchange(verifying, false);
					if (!result)
					{
						presence.checked(nullptr, false);
						return finish(std::unexpected(Fault::provider));
					}
					auto& profile = result->snapshot->profile;
					if (profile.fault != Fault::conflict)
						presence.checked(result->verified ? &profile : nullptr, result->rotated);
					if (identity_only)
					{
						if (profile.issue != Issue::none && !profile.fault) last_issue = profile.issue;
						return;
					}
					// Only a local sign-out is authorized while the provider cannot
					// confirm the account. Do not publish stale orders or a foreign ID.
					if (!edit && profile.fault == Fault::provider && result->had_session)
					{
						Snapshot recovery;
						recovery.profile.issue = Issue::unavailable;
						return present(recovery, {});
					}
					if (profile.fault) return finish(std::unexpected(*profile.fault));
					if (profile.token.empty())
					{
						if (profile.issue == Issue::none &&
							(last_issue == Issue::expired || last_issue == Issue::unverified))
							profile.issue = last_issue;
						if (edit)
						{
							last_issue = profile.issue;
							return finish(std::unexpected(Fault::conflict));
						}
					}
					if (edit) return reserve(*result, *edit);
					reconcile(std::move(result->snapshot));
				});
			if (!job)
			{
				if (std::exchange(verifying, false)) presence.checked(nullptr, false);
				finish(std::unexpected(Fault::busy));
			}
		}

		void handle(ReadMarket)
		{
			refresh();
		}
		void handle(LoginMarket op)
		{
			refresh(std::move(op));
		}

		void handle(LogoutMarket op)
		{
			if (cursor != op.expected) return finish(std::unexpected(Fault::conflict));
			compute::Graph graph;
			auto out = graph.blocking([file = secret](std::stop_token) { return bool(file.replace({})); });
			auto job = jobs.submit(std::move(graph), out,
				[this](Result<bool> ok)
				{
					if (!ok || !*ok) return finish(std::unexpected(Fault::storage));
					presence.checked(nullptr, true);
					Snapshot empty;
					present(empty, {});
				});
			if (!job) finish(std::unexpected(Fault::busy));
		}

		void handle(LookupOrderChange key)
		{
			if (key.account != owner) return finish(std::unexpected(Fault::conflict));
			writes.accept([scope = remote.scope + owner, key](Store& db) { return db.effect(scope, key.identity); },
				[this](Answer result) { finish(std::move(result)); });
		}

		void handle(ReviewOrderChange review)
		{
			if (review.expected != cursor || observed.empty() || review.change.account != owner ||
				unresolved != review.change.identity)
				return finish(std::unexpected(Fault::conflict));
			writes.accept([scope = remote.scope + owner, id = review.change.identity](Store& db)
				{ return db.settle(scope, id, EffectState::reviewed); },
				[this](Answer result)
				{
					if (result)
					{
						unresolved.clear();
						++cursor.revision;
					}
					finish(std::move(result));
				});
		}

		void handle(EditOrders edit)
		{
			if (owner != edit.account) return finish(std::unexpected(Fault::conflict));
			auto probe = [scope = remote.scope + owner, id = edit.identity, hash = account::fingerprint(edit)](
							 Store& db)
			{
				return db.effect(scope, id, hash);
			};
			writes.accept(std::move(probe),
				[this, edit = std::move(edit)](Answer prior) mutable
				{
					if (stopping) return;
					if (prior || prior.error() != Fault::expired) return finish(std::move(prior));
					if (edit.expected != cursor || observed.empty() || !unresolved.empty())
						return finish(std::unexpected(Fault::conflict));
					refresh({}, std::move(edit));
				});
		}
	};

	MarketAccounts::MarketAccounts() = default;
	MarketAccounts::~MarketAccounts() = default;
	void MarketAccounts::start(uv_loop_t& loop, Jobs& jobs, Http& http, Writes& writes, std::string const& root,
		bool managed, std::uint64_t epoch, Publish publish, std::string previous)
	{
		state_ = std::make_unique<State>(
			loop, jobs, http, writes, root, managed, epoch, std::move(publish), std::move(previous));
	}
	void MarketAccounts::request(std::uint64_t ticket, MarketRequest request)
	{
		auto& s = *state_;
		if (s.remote.origin.empty()) return s.publish(ticket, std::unexpected(Fault::provider));
		if (auto* watch = std::get_if<WatchPresence>(&request.action)) return s.presence.watch(ticket, *watch);
		if (s.stopping || s.active || s.verifying || !s.presence.idle())
			return s.publish(ticket, std::unexpected(Fault::busy));
		if (auto* set = std::get_if<SetPresence>(&request.action))
		{
			if (s.owner != set->account) return s.publish(ticket, std::unexpected(Fault::conflict));
			return s.presence.set(ticket, *set);
		}
		s.active = ticket;
		std::visit(
			[&s](auto& op)
			{
				if constexpr (requires { s.handle(std::move(op)); }) s.handle(std::move(op));
			},
			request.action);
	}
	void MarketAccounts::cancel(Ticket id)
	{
		state_->presence.cancel(id);
	}
	void MarketAccounts::demand(bool desktop, bool game)
	{
		state_->presence.demand(desktop, game);
	}
	void MarketAccounts::tick()
	{
		auto& s = *state_;
		s.presence.tick();
		if (!s.stopping && !s.active && !s.verifying && s.presence.needs_verification()) s.refresh({}, {}, true);
	}
	bool MarketAccounts::idle() const
	{
		return !state_ || (!state_->active && !state_->verifying && state_->presence.idle());
	}
	void MarketAccounts::stop()
	{
		if (!state_) return;
		state_->stopping = true;
		state_->presence.stop();
	}
} // namespace retinue::service
