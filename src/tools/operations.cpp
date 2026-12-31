module;
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

module retinue.tools;

namespace retinue::tools
{
	using namespace std::chrono_literals;
	using namespace service;

	std::string_view name(Game game)
	{
		switch (game)
		{
		case Game::warframe: return "warframe";
		case Game::poe2: return "poe2";
		case Game::arc: return "arc";
		}
		std::unreachable();
	}

	std::optional<Game> game(std::string_view id)
	{
		for (auto g : {Game::warframe, Game::poe2, Game::arc})
			if (name(g) == id) return g;
		return {};
	}

	std::optional<RefreshKnowledge> refresh(std::string_view name)
	{
		for (auto& entry : sources)
			if (entry.name == name) return RefreshKnowledge{entry.id};
		return {};
	}

	PublicSource const& source(KnowledgeSource id)
	{
		for (auto& entry : sources)
			if (entry.id == id) return entry;
		std::unreachable();
	}

	bool visible(query::Dataset const& table, Audience audience)
	{
		return audience != Audience::catalog || table.access == query::Access::catalog;
	}

	namespace
	{
		Status validate(ReadDataset& op, Audience audience)
		{
			auto* schema = query::dataset(op.dataset);
			if (!schema || !visible(*schema, audience)) return fail(Errc::invalid, "unknown or unavailable dataset");
			if (!op.valid_language()) return fail(Errc::invalid, "expected a language code on announcements");
			if (op.offset > 500000) return fail(Errc::invalid, "offset must be 0 to 500000");
			if (op.limit > 5000) return fail(Errc::invalid, "limit must be 0 to 5000");
			if (op.expected ? (!op.offset || !op.limit || !op.expected->epoch || !op.expected->revision) :
							  op.as_of_ms && (audience != Audience::terminal || schema->source != query::Source::world))
				return fail(Errc::invalid, "invalid dataset continuation");
			if (op.filter.size() > 2048 || op.filter.contains('\0'))
				return fail(Errc::invalid, "invalid query length or character");
			if (op.descending && op.order.empty()) return fail(Errc::invalid, "descending requires a sort field");
			if (!schema->order(op.order, op.descending)) return fail(Errc::invalid, "unknown or invalid sort field");
			if (!op.view.empty() && (op.dataset != "player" || (op.view != "auto" && op.view != "typed" &&
																   op.view != "raw" && op.view != "both")))
				return fail(Errc::invalid, "view must be auto, typed, raw or both on the player dataset");
			if (op.fields.empty())
				for (auto& f : schema->fields)
					if (f.selected) op.fields.emplace_back(f.name);
			if (op.fields.size() > 32) return fail(Errc::invalid, "select at most 32 fields");
			for (auto it = op.fields.begin(); it != op.fields.end(); ++it)
			{
				if (!schema->field(*it) && !schema->path(*it)) return fail(Errc::invalid, "unknown dataset field");
				if (std::find(op.fields.begin(), it, *it) != it) return fail(Errc::invalid, "duplicate dataset field");
			}
			return {};
		}

		bool accepts(query::Field const& field, DatasetPage::Value const& cell)
		{
			if (std::holds_alternative<std::monostate>(cell)) return field.nullable;
			switch (field.type)
			{
			case query::Kind::text: return std::holds_alternative<std::string>(cell);
			case query::Kind::instant:
			case query::Kind::count: return std::holds_alternative<std::uint64_t>(cell);
			case query::Kind::integer: return std::holds_alternative<std::int64_t>(cell);
			case query::Kind::number: return std::holds_alternative<double>(cell);
			case query::Kind::flag: return std::holds_alternative<bool>(cell);
			case query::Kind::dynamic: return true;
			}
			std::unreachable();
		}

		bool matches(Request const& op, Answer const& reply)
		{
			if (!reply) return true;
			return std::visit(
				[&]<class T>(T const& value)
				{
					if constexpr (std::is_same_v<T, ReadService>) return std::holds_alternative<ServiceStatus>(*reply);
					if constexpr (std::is_same_v<T, SetLifetime>)
					{
						auto* status = std::get_if<ServiceStatus>(&*reply);
						return status && status->lifetime && status->lifetime->override_seconds == value.idle_seconds;
					}
					if constexpr (std::is_same_v<T, RefreshKnowledge>)
					{
						auto* receipt = std::get_if<KnowledgeReceipt>(&*reply);
						return receipt && receipt->source == value.source &&
						       !receipt->snapshot.empty() == value.export_snapshot;
					}
					if constexpr (std::is_same_v<T, ReadSession>)
					{
						auto* session = std::get_if<Session>(&*reply);
						return session && session->game == value.game;
					}
					if constexpr (std::is_same_v<T, WatchExile>) return std::holds_alternative<ExileSession>(*reply);
					if constexpr (std::is_same_v<T, ReadIncidents>)
					{
						auto* report = std::get_if<Incidents>(&*reply);
						return report && report->history == value.history;
					}
					if constexpr (std::is_same_v<T, Command>) return std::holds_alternative<CommandResult>(*reply);
					if constexpr (std::is_same_v<T, ReadBuilds>) return std::holds_alternative<Builds>(*reply);
					if constexpr (std::is_same_v<T, PlanBuild>)
					{
						auto* plan = std::get_if<FormaPlan>(&*reply);
						if (!plan) return false;
						auto* saved = std::get_if<BuildReceipt>(&value.input);
						if (auto* read = std::get_if<ReadPlan>(&value.input))
						{
							if (!read->stamp || plan->plan_stamp != read->stamp) return false;
							saved = &read->group;
						}
						if (!saved) return !plan->saved;
						return plan->saved && plan->saved->id == saved->id && plan->saved->revision == saved->revision;
					}
					if constexpr (std::is_same_v<T, ReadStats>) return std::holds_alternative<BuildStats>(*reply);
					if constexpr (std::is_same_v<T, ReadQuote>)
					{
						auto* sale = std::get_if<Sale>(&*reply);
						return sale && sale->slug == value.slug &&
						       sale->summary.has_value() == value.summary_ttl.has_value();
					}
					if constexpr (std::is_same_v<T, ReadDataset>) return std::holds_alternative<DatasetPage>(*reply);
					if constexpr (std::is_same_v<T, ReadNotifications> || std::is_same_v<T, SetNotifications>)
						return std::holds_alternative<Notifications>(*reply);
					return false;
				},
				op);
		}

		template <class Driver>
		Result<Answer> wait_for(Driver& stream, Deadline end)
		{
			session::Poll poll;
			while (Clock::now() < end)
			{
				auto step = stream.advance();
				if (!step) return std::unexpected(step.error());
				if (*step) return std::move(**step);
				poll.clear();
				stream.watch(poll);
				if (auto ok = poll.wait(end); !ok) return std::unexpected(ok.error());
			}
			return fail(Errc::cancelled, "service deadline reached");
		}
	} // namespace

	Invocation::Invocation(Connection stream, Request request, Deadline end)
		: stream_(std::move(stream)), request_(std::move(request)), deadline_(end)
	{
		if (auto* op = std::get_if<ReadDataset>(&request_))
		{
			// Nonzero wire offsets require a pinned cursor (including the clock
			// for relative queries). Obtain one row, then seek without walking.
			offset_ = op->offset;
			limit_ = op->limit;
			if (!op->expected) op->offset = 0;
			op->limit = offset_ && !op->expected && limit_ ? 1u : std::min(op->limit, 500u);
		}
	}

	Status Invocation::issue()
	{
		if (Clock::now() >= deadline_) return fail(Errc::cancelled, "service deadline reached");
		return std::visit([this](auto const& op) { return stream_.begin(op); }, request_);
	}

	Result<Invocation> Invocation::start(
		std::string const& path, Request request, Deadline end, Audience audience, RefreshAccess access)
	{
		if (auto* op = std::get_if<ReadDataset>(&request))
		{
			if (auto ok = validate(*op, audience); !ok) return std::unexpected(ok.error());
		}
		else if (auto* refresh = std::get_if<RefreshKnowledge>(&request))
		{
			if (audience != Audience::terminal && (access != RefreshAccess::allow || refresh->export_snapshot))
				return fail(Errc::invalid, "refresh is disabled");
		}
		else if (auto* read = std::get_if<WatchExile>(&request))
		{
			// A one-shot observation is not permission to grant streaming credit.
			if ((audience != Audience::player && audience != Audience::terminal) || read->applied != Cursor{} ||
				!read->events || !read->include_history)
				return fail(Errc::invalid, "not an exposed operation");
		}
		else if (audience != Audience::terminal && !std::holds_alternative<ReadService>(request))
		{
			auto* plan = std::get_if<PlanBuild>(&request);
			if (!plan || !std::holds_alternative<FormaLoadout>(plan->input))
				return fail(Errc::invalid, "not an exposed operation");
		}
		auto stream = Connection::connect(path);
		if (!stream) return std::unexpected(stream.error());
		Invocation call(std::move(*stream), std::move(request), end);
		if (auto ok = call.issue(); !ok) return std::unexpected(ok.error());
		return call;
	}

	Result<bool> Invocation::append(DatasetPage page)
	{
		auto& op = std::get<ReadDataset>(request_);
		if (page.fields != op.fields || page.total < op.offset || (op.expected && page.cursor != *op.expected) ||
			((op.expected || op.as_of_ms) && page.as_of_ms != op.as_of_ms) ||
			page.rows.size() != std::min(op.limit, page.total - op.offset) ||
			(page_ && (page.cursor != page_->cursor || page.total != page_->total || page.as_of_ms != page_->as_of_ms ||
						  page.stale_observed_ms != page_->stale_observed_ms ||
						  page.world_revision != page_->world_revision)))
			return fail(Errc::decode, "inconsistent dataset continuation");
		auto const* schema = query::dataset(op.dataset);
		for (std::size_t i = 0; i < op.fields.size(); ++i)
		{
			auto* field = schema->field(op.fields[i]);
			if (!field && schema->path(op.fields[i])) continue;
			if (!field) return fail(Errc::decode, "unknown dataset field");
			for (auto& row : page.rows)
				if (!accepts(*field, row[i])) return fail(Errc::decode, "unexpected dataset cell type");
		}
		if (!page_)
		{
			page_ = std::move(page);
			if (offset_ && !op.expected) page_->rows.clear();
		}
		else std::move(page.rows.begin(), page.rows.end(), std::back_inserter(page_->rows));
		auto returned = unsigned(page_->rows.size());
		op.offset = offset_ + returned;
		if (op.offset >= page_->total || returned == limit_) return true;
		op.expected = page_->cursor;
		op.as_of_ms = page_->as_of_ms;
		op.limit = std::min(500u, limit_ - returned);
		if (auto ok = issue(); !ok) return std::unexpected(ok.error());
		return false;
	}

	Result<std::optional<Answer>> Invocation::advance()
	{
		if (Clock::now() >= deadline_) return fail(Errc::cancelled, "service deadline reached");
		auto result = stream_.advance();
		if (!result || !*result) return result;
		Answer& reply = **result;
		if (!matches(request_, reply)) return fail(Errc::decode, "unexpected service response");
		if (!reply || !std::holds_alternative<ReadDataset>(request_)) return result;
		auto done = append(std::move(std::get<DatasetPage>(*reply)));
		if (!done) return std::unexpected(done.error());
		if (!*done) return {};
		return std::optional<Answer>{std::move(*page_)};
	}

	std::optional<ReadDataset> Invocation::continuation(DatasetPage const& page) const
	{
		auto* op = std::get_if<ReadDataset>(&request_);
		if (!op || page.rows.empty() || op->offset >= page.total || op->offset > 500000) return {};
		auto next = *op;
		next.expected = page.cursor;
		next.as_of_ms = page.as_of_ms;
		next.limit = limit_;
		return next;
	}

	Result<Answer> Invocation::wait()
	{
		return wait_for(*this, deadline_);
	}

	Result<CollectorReport> collect(Connection& stream, ReadCollectors request, Deadline end)
	{
		if (auto started = stream.begin(request); !started) return std::unexpected(started.error());
		auto answer = wait_for(stream, end);
		if (!answer) return std::unexpected(answer.error());
		if (!*answer)
		{
			if (answer->error() == Fault::expired) return fail(Errc::invalid, "no live collector or active watch");
			return std::unexpected(Error{Errc::invalid, service::describe(answer->error())});
		}
		auto* value = std::get_if<CollectorReport>(&**answer);
		if (!value || (request.action == ReadCollectors::Action::snapshot) == bool(value->watch) ||
			(!request.job.empty() && (!value->watch || value->watch->id != request.job)))
			return fail(Errc::decode, "unexpected collector report");
		return std::move(*value);
	}

	Result<Answer> invoke(std::string const& path, Request op, Deadline end)
	{
		auto call = Invocation::start(path, std::move(op), end, Audience::terminal);
		if (!call) return std::unexpected(call.error());
		return call->wait();
	}

	Subscription::Subscription(std::string const& path, Feed feed, WatchPlayer::View view)
		: path_(path), feed_(feed), player_view_(view)
	{
	}

	Result<Answer> Subscription::receive(Deadline end)
	{
		if (!stream_)
		{
			auto channel = Connection::connect(path_);
			if (!channel) return std::unexpected(channel.error());
			stream_.emplace(std::move(*channel));
		}
		Status sent;
		switch (feed_)
		{
		case Feed::player: sent = stream_->begin(WatchPlayer{applied_, player_view_}); break;
		case Feed::notifications: sent = stream_->begin(WatchNotifications{applied_}); break;
		case Feed::foundry: sent = stream_->begin(WatchFoundry{applied_}); break;
		case Feed::fissures: sent = stream_->begin(WatchFissures{applied_}); break;
		case Feed::calendar: sent = stream_->begin(WatchCalendar{applied_}); break;
		case Feed::exile:
		case Feed::events: sent = stream_->begin(WatchExile{applied_, feed_ == Feed::events, !applied_.epoch}); break;
		}
		if (!sent) return std::unexpected(sent.error());
		return wait_for(*stream_, end);
	}

	Result<Update const*> Subscription::next(Deadline end, bool reconnect)
	{
		auto delay = 25ms;
		std::optional<Deadline> retry;
		while (Clock::now() < end)
		{
			auto result = receive(std::min(end, Clock::now() + 35s));
			if (!result)
			{
				stream_.reset();
				if (result.error().code == Errc::cancelled && Clock::now() >= end) break;
				if (!reconnect || (result.error().code != Errc::io && result.error().code != Errc::cancelled))
					return std::unexpected(result.error());
				if (!retry) retry = std::min(end, Clock::now() + 10s);
				if (Clock::now() >= *retry) return std::unexpected(result.error());
				std::this_thread::sleep_until(std::min(*retry, Clock::now() + delay));
				delay = std::min(delay * 2, 500ms);
				continue;
			}
			if (!*result)
			{
				if (result->error() == Fault::timeout && reconnect) continue;
				return std::unexpected(Error{Errc::invalid, describe(result->error())});
			}
			delta_ = false;
			if (feed_ == Feed::foundry)
			{
				auto* page = std::get_if<Foundry>(&**result);
				if (!page) return fail(Errc::decode, "expected foundry projection");
				if (!std::holds_alternative<FoundryView>(update_)) update_.emplace<FoundryView>();
				auto& view = std::get<FoundryView>(update_);
				if (auto ok = view.apply(*page); !ok)
				{
					if (!page->base || !applied_.epoch) return std::unexpected(ok.error());
					applied_ = {};
					continue;
				}
				delta_ = page->base.has_value();
			}
			else if (auto* page = std::get_if<DatasetPage>(&**result); page && feed_ == Feed::player)
			{
				using enum WatchPlayer::View;
				std::vector<std::string> fields{"source", "updated_at"};
				if (player_view_ != metadata) fields.push_back(player_view_ == hud ? "hud" : "full");
				if (page->fields != fields || page->total != 1 || page->rows.size() != 1 ||
					(page->cursor.epoch == applied_.epoch && page->cursor.revision <= applied_.revision))
					return fail(Errc::decode, "invalid player revision");
				auto& row = page->rows.front();
				if (!std::holds_alternative<std::string>(row[0]) ||
					(row[1].index() && !std::holds_alternative<std::uint64_t>(row[1])) ||
					(player_view_ != metadata && !std::holds_alternative<DatasetPage::Json>(row[2])))
					return fail(Errc::decode, "invalid player projection");
				update_ = std::move(*page);
			}
			else if (auto* list = std::get_if<Fissures>(&**result); list && feed_ == Feed::fissures)
			{
				update_ = std::move(*list);
			}
			else if (auto* list = std::get_if<Calendar>(&**result); list && feed_ == Feed::calendar)
			{
				update_ = std::move(*list);
			}
			else if (auto* session = std::get_if<ExileSession>(&**result);
				session && (feed_ == Feed::exile || feed_ == Feed::events))
			{
				if (feed_ == Feed::events)
				{
					// Advance across quiet observations without emitting empty batches.
					auto* prior = std::get_if<Events>(&update_);
					bool connected = session->lease.has_value();
					if (prior && prior->connected == connected && session->events.empty() && !session->gap)
					{
						applied_ = session->cursor;
						continue;
					}
					update_ = Events{session->cursor, connected, session->gap, std::move(session->events),
						session->historical ? session->latest->observed_ms : 0};
				}
				else update_ = std::move(*session);
			}
			else if (auto* state = std::get_if<Notifications>(&**result); state && feed_ == Feed::notifications)
			{
				update_ = std::move(*state);
			}
			else return fail(Errc::decode, "unexpected subscription payload");
			applied_ = std::visit([](auto& value) { return value.cursor; }, update_);
			return &update_;
		}
		return nullptr;
	}
} // namespace retinue::tools
