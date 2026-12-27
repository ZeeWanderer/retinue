module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

export module retinue.session.service;
export import retinue.connection;

namespace retinue::session
{
	using namespace std::chrono_literals;
	using Moment = Poll::Clock::time_point;

	// A read belongs to the activation that issued it. Destroying it withdraws
	// the interest, including a partially sent request or a pending long poll.
	export class Read
	{
		std::optional<service::Connection> connection_;
		std::unique_ptr<service::Operation> after_attach_;
		Moment deadline_{};

	public:
		bool pending() const
		{
			return connection_.has_value();
		}
		void cancel()
		{
			after_attach_.reset();
			connection_.reset();
		}

		Status start_desktop(service::Operation request, Moment deadline)
		{
			if (auto ok = start(service::AttachDesktop{}, deadline); !ok) return ok;
			after_attach_ = std::make_unique<service::Operation>(std::move(request));
			return {};
		}

		Status start(service::Operation request, Moment deadline)
		{
			if (pending()) return fail(Errc::invalid, "read already in flight");
			auto socket = service::Connection::connect(service::endpoint());
			if (!socket) return std::unexpected(socket.error());
			if (auto ok = socket->begin(std::move(request)); !ok) return ok;
			connection_ = std::move(*socket);
			deadline_ = deadline;
			return {};
		}

		void watch(Poll& poll, std::optional<Moment>& until) const
		{
			if (!connection_) return;
			(void)connection_->watch(poll);
			if (!until || deadline_ < *until) until = deadline_;
		}

		Result<std::optional<service::Answer>> take(Moment now)
		{
			if (!connection_) return {};
			if (now >= deadline_)
			{
				cancel();
				return fail(Errc::io, "service read timed out");
			}
			auto next = connection_->advance();
			if (after_attach_ && next && *next && **next)
			{
				auto* lease = std::get_if<service::DesktopLease>(&***next);
				auto op = std::move(after_attach_);
				if (lease && lease->epoch)
				{
					if (auto ok = connection_->begin(std::move(*op)); ok) return {};
				}
				cancel();
				return fail(Errc::io, "desktop authorization failed");
			}
			if (!next || *next) cancel();
			return next;
		}
	};

	// Keep only the last outcome per public name. Hold a submitted batch until
	// acknowledged, without letting a retry replace a more recent observation.
	export class ArtworkChecks
	{
		using Key = std::pair<service::ImageSource, std::string>;
		std::map<Key, bool> pending_;
		service::ReportArtwork sent_;
		Moment due_{};

	public:
		void observe(service::ReportArtwork batch, Moment now)
		{
			if (batch.results.empty()) return;
			if (pending_.empty()) due_ = now + 100ms;
			for (auto& row : batch.results) pending_[{row.source, std::move(row.name)}] = row.decoded;
		}
		std::optional<Moment> deadline() const
		{
			if (pending_.empty()) return {};
			return due_;
		}
		std::optional<service::ReportArtwork> next(Moment now)
		{
			if (now < due_ || pending_.empty() || !sent_.results.empty()) return {};
			while (!pending_.empty() && sent_.results.size() < service::ReportArtwork::limit)
			{
				auto node = pending_.extract(pending_.begin());
				sent_.results.emplace_back(node.key().first, std::move(node.key().second), node.mapped());
			}
			return sent_;
		}
		void finish(bool accepted, Moment now)
		{
			if (!accepted && !sent_.results.empty())
			{
				for (auto& row : sent_.results) pending_.try_emplace(Key{row.source, std::move(row.name)}, row.decoded);
				due_ = now + 2s;
			}
			sent_.results.clear();
		}
	};

	// One producer socket owns the game lease. The independent command reader
	// proves ownership with the lease and peer PID, not a second game attach.
	export class GameLink
	{
		enum class Pending
		{
			idle,
			attach,
			health,
			observation,
			receipt
		};
		service::Game game_;
		std::optional<ProcessId> process_;
		std::optional<service::Connection> producer_;
		std::optional<service::GameLease> lease_;
		Read commands_;
		std::optional<service::CommandResult> receipt_;
		std::optional<Poll::Watch> idle_;
		Pending pending_{};
		Moment retry_{}, deadline_{}, listen_{};
		std::chrono::milliseconds backoff_{50};
		std::string_view error_;
		bool changed_{};

		void clear()
		{
			producer_.reset();
			commands_.cancel();
			lease_.reset();
			receipt_.reset();
			idle_.reset();
			pending_ = Pending::idle;
			listen_ = {};
			changed_ = false;
		}
		void retry(Moment now, std::string_view why)
		{
			clear();
			retry_ = now + backoff_;
			backoff_ = std::min(2 * backoff_, 2000ms);
			if (error_ != why) std::fprintf(stderr, "companion: %.*s\n", int(why.size()), why.data());
			error_ = why;
		}
		void send(Moment now, Pending role, service::Operation op)
		{
			if (auto ok = producer_->begin(std::move(op)); !ok) return retry(now, ok.error().operation);
			pending_ = role;
			deadline_ = now + (role == Pending::attach ? 5s : 30s);
		}

		bool receive(Moment now, auto& owner)
		{
			if (now >= deadline_)
			{
				retry(now, "no producer receipt");
				return false;
			}
			auto result = producer_->advance();
			if (!result)
			{
				retry(now, result.error().operation);
				return false;
			}
			if (!*result) return true;
			auto& answer = **result;
			auto role = std::exchange(pending_, Pending::idle);
			if (role == Pending::observation)
			{
				if (owner.accept(answer))
				{
					backoff_ = 50ms;
					return true;
				}
				retry(now, answer ? "unexpected observation receipt" : service::describe(answer.error()));
				return false;
			}
			if (!answer)
			{
				// The requester may have gone away after applying the command.
				if (role == Pending::receipt && answer.error() == service::Fault::expired) return true;
				retry(now, service::describe(answer.error()));
				return false;
			}
			if (role == Pending::attach)
			{
				auto* lease = std::get_if<service::GameLease>(&*answer);
				if (lease && lease->game == game_)
				{
					lease_ = *lease;
					owner.connected();
					error_ = {};
					return true;
				}
			}
			else if (std::holds_alternative<service::Receipt>(*answer)) return true;
			retry(now, "unexpected producer receipt");
			return false;
		}

		void listen(Moment now, auto& owner)
		{
			if (commands_.pending())
			{
				auto result = commands_.take(now);
				if (!result)
				{
					listen_ = now + 250ms;
					return;
				}
				if (!*result) return;
				auto& answer = **result;
				if (answer)
				{
					auto* job = std::get_if<service::Dispatch>(&*answer);
					if (!job || job->command.game != game_) return retry(now, "invalid control dispatch");
					receipt_ = owner.apply(*job, now);
					// Counter reads are self-contained and must not invalidate the player projection.
					changed_ = job->command.action != service::Action::sample_collectors;
				}
				else if (answer.error() == service::Fault::expired)
				{
					return retry(now, "expired game lease");
				}
				else if (answer.error() != service::Fault::timeout) listen_ = now + 250ms;
			}
			if (now >= listen_ && !commands_.start(service::WatchCommand{*lease_}, now + 2min)) listen_ = now + 250ms;
		}

	public:
		explicit GameLink(service::Game game) : game_(game) {}
		bool connected() const
		{
			return lease_.has_value();
		}
		bool ready() const
		{
			return connected() && pending_ == Pending::idle;
		}
		service::GameLease const* lease() const
		{
			return lease_ ? &*lease_ : nullptr;
		}
		bool settling() const
		{
			return receipt_ || pending_ == Pending::receipt;
		}

		void bind(std::optional<ProcessId> process)
		{
			if (process_ == process) return;
			clear();
			process_ = process;
			retry_ = {};
			backoff_ = 50ms;
		}
		void advance(Moment now, Poll const& previous, auto& owner)
		{
			if (!process_ || now < retry_) return;
			if (idle_ && previous.readable(*idle_)) clear();
			if (!producer_)
			{
				auto socket = service::Connection::connect(service::endpoint());
				if (!socket) return retry(now, socket.error().operation);
				producer_ = std::move(*socket);
				send(now, Pending::attach, service::AttachGame{game_, *process_});
				if (!producer_) return;
			}
			if (pending_ != Pending::idle && !receive(now, owner)) return;
			if (!lease_) return;
			listen(now, owner);
			if (!lease_ || pending_ != Pending::idle) return;
			// Make a visibility change observable before the caller gets its
			// receipt. Further evidence cannot indefinitely delay that receipt.
			if (!receipt_ || changed_)
			{
				if (auto report = owner.health(std::exchange(changed_, false)))
					return send(now, Pending::health, std::move(*report));
			}
			if (receipt_) return send(now, Pending::receipt, std::move(*std::exchange(receipt_, {})));
			if (auto op = owner.next()) send(now, Pending::observation, std::move(*op));
		}

		void watch(Poll& poll, std::optional<Moment>& until)
		{
			if (!process_) return;
			auto wake = [&](Moment at)
			{
				if (!until || at < *until) until = at;
			};
			idle_.reset();
			if (!producer_) return wake(retry_);
			auto io = producer_->watch(poll);
			if (pending_ == Pending::idle) idle_ = io;
			else wake(deadline_);
			if (!lease_) return;
			if (!commands_.pending()) wake(listen_);
			else commands_.watch(poll, until);
		}
	};
} // namespace retinue::session
