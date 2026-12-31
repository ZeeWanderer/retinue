module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <set>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		static_assert(
			int(Game::warframe) == wire::WARFRAME && int(Game::poe2) == wire::POE2 && int(Game::arc) == wire::ARC);
		static_assert(int(Action::sample_collectors) == wire::Command::SAMPLE_COLLECTORS);
		bool known_game(wire::Game value)
		{
			return wire::Game_IsValid(value) && value != wire::GAME_UNSPECIFIED;
		}
	} // namespace
	void write_lease(wire::GameLease* msg, GameLease value)
	{
		msg->set_game(wire::Game(value.game));
		msg->set_epoch(value.epoch);
		msg->set_lease(value.lease);
	}
	std::optional<GameLease> read_lease(wire::GameLease const& lease)
	{
		if (!known_game(lease.game()) || !lease.epoch() || !lease.lease()) return {};
		return GameLease{Game(lease.game()), lease.epoch(), lease.lease()};
	}
	namespace
	{
		void write_health(wire::ReportHealth* msg, ReportHealth const& report)
		{
			msg->set_build(report.build);
			msg->set_overlay(report.overlay);
			msg->set_hud(report.hud);
			msg->set_player_sources(report.player_sources);
			if (report.capture)
			{
				auto& value = *report.capture;
				auto* dst = msg->mutable_capture();
				dst->set_job(value.job);
				dst->set_state(value.state);
				dst->set_directory(value.directory);
				dst->set_error(value.error);
				dst->set_elapsed_ms(value.elapsed_ms);
				dst->set_read_bytes(value.read_bytes);
				dst->set_written_bytes(value.written_bytes);
				dst->set_expires_ms(value.expires_ms);
			}
			for (auto& entry : report.checks)
			{
				auto* row = msg->add_checks();
				row->set_name(entry.name);
				row->set_detail(entry.detail);
				if (entry.passed) row->set_passed(*entry.passed);
			}
		}
		std::optional<ReportHealth> read_health(wire::ReportHealth const& msg)
		{
			if (msg.build().empty() || !bounded(msg.build(), 128) || msg.checks_size() > 256) return {};
			ReportHealth report{msg.build(), msg.overlay(), msg.hud(), {}};
			if (msg.player_sources().size() > 16384) return {};
			report.player_sources = msg.player_sources();
			if (msg.has_capture())
			{
				auto& row = msg.capture();
				if (row.job().empty() || !bounded(row.job(), 128) || row.state().empty() || !bounded(row.state(), 32) ||
					!bounded(row.directory(), 4095) || !bounded(row.error(), 1024) || row.expires_ms() > INT64_MAX)
					return {};
				report.capture.emplace(row.job(), row.state(), row.directory(), row.error(), row.elapsed_ms(),
					row.read_bytes(), row.written_bytes(), row.expires_ms());
			}
			std::set<std::string_view> names;
			for (auto& row : msg.checks())
			{
				if (row.name().empty() || row.name().starts_with("service.") || !bounded(row.name(), 128) ||
					!bounded(row.detail(), 1024) || !names.insert(row.name()).second)
					return {};
				auto& check = report.checks.emplace_back();
				check.name = row.name();
				check.detail = row.detail();
				if (row.has_passed()) check.passed = row.passed();
			}
			return report;
		}
		void write_command(wire::Command* msg, Command const& value)
		{
			msg->set_game(wire::Game(value.game));
			msg->set_action(wire::Command::Action(value.action));
			msg->set_directory(value.directory);
			msg->set_timeout_ms(value.timeout_ms);
			msg->set_wait_for_reader(value.wait_for_reader);
		}
		std::optional<Command> read_command(wire::Command const& msg)
		{
			if (!known_game(msg.game()) || !wire::Command::Action_IsValid(msg.action()) ||
				msg.action() == wire::Command::UNKNOWN)
				return {};
			if (msg.action() == wire::Command::CAPTURE_REWARDS)
			{
				if (msg.game() != wire::WARFRAME || !msg.directory().starts_with('/') ||
					!bounded(msg.directory(), 4095) || msg.timeout_ms() > 86400000)
					return {};
			}
			else if (!msg.directory().empty() || msg.timeout_ms() ||
					 ((msg.action() == wire::Command::CANCEL_CAPTURE ||
						  msg.action() == wire::Command::SAMPLE_COLLECTORS) &&
						 msg.game() != wire::WARFRAME))
				return {};
			if (msg.wait_for_reader() && (msg.game() == wire::ARC || msg.action() > wire::Command::OVERLAY_HIDE))
				return {};
			return Command{
				Game(msg.game()), Action(msg.action()), msg.directory(), msg.timeout_ms(), msg.wait_for_reader()};
		}
		void write_sample(wire::CollectorSample* msg, CollectorSample const& v)
		{
			auto queue = [](auto* out, CollectorSample::Queue const& q)
			{
				out->set_items(q.items);
				out->set_bytes(q.bytes);
				out->set_peak_items(q.peak_items);
				out->set_peak_bytes(q.peak_bytes);
				out->set_dropped_items(q.dropped_items);
			};
			auto timing = [](auto* out, CollectorSample::Timing const& t)
			{
				out->set_count(t.count);
				out->set_total_us(t.total_us);
				out->set_max_us(t.max_us);
			};
			msg->set_observed_ms(v.observed_ms);
			msg->set_active(v.active);
			msg->set_updates(v.updates);
			msg->set_read_errors(v.read_errors);
			msg->set_candidates(v.candidates);
			msg->set_candidate_bytes(v.candidate_bytes);
			queue(msg->mutable_queue(), v.queue);
			timing(msg->mutable_interval(), v.interval);
			timing(msg->mutable_work(), v.work);
			timing(msg->mutable_delay(), v.delay);
			timing(msg->mutable_decode(), v.decode);
			msg->set_debug_active(v.debug_active);
			msg->set_debug_lines(v.debug_lines);
			queue(msg->mutable_debug_queue(), v.debug_queue);
		}
		std::optional<CollectorSample> read_sample(wire::CollectorSample const& msg)
		{
			if (!msg.observed_ms() || !msg.has_queue() || !msg.has_interval() || !msg.has_work() || !msg.has_delay() ||
				!msg.has_decode() || !msg.has_debug_queue())
				return {};
			auto queue = [](auto const& q)
			{
				return CollectorSample::Queue{q.items(), q.bytes(), q.peak_items(), q.peak_bytes(), q.dropped_items()};
			};
			auto timing = [](auto const& t)
			{
				return CollectorSample::Timing{t.count(), t.total_us(), t.max_us()};
			};
			return CollectorSample{msg.observed_ms(), msg.active(), msg.updates(), msg.read_errors(), msg.candidates(),
				msg.candidate_bytes(), queue(msg.queue()), timing(msg.interval()), timing(msg.work()),
				timing(msg.delay()), timing(msg.decode()), msg.debug_active(), msg.debug_lines(),
				queue(msg.debug_queue())};
		}
		void write_job(wire::CollectorReport::Job* msg, CollectorReport::Job const& value)
		{
			msg->set_id(value.id);
			msg->set_state(wire::CollectorReport::Job::State(value.state));
			msg->set_started_ms(value.started_ms);
			msg->set_expires_ms(value.expires_ms);
			msg->set_samples(value.samples);
			msg->set_skipped(value.skipped);
		}
		std::optional<CollectorReport::Job> read_job(wire::CollectorReport::Job const& msg)
		{
			using Job = wire::CollectorReport::Job;
			if (msg.id().empty() || !bounded(msg.id(), 64) || !Job::State_IsValid(msg.state()) ||
				msg.state() == Job::UNKNOWN || !msg.started_ms() || msg.expires_ms() <= msg.started_ms() ||
				msg.expires_ms() - msg.started_ms() > 1800000 || msg.samples() > 1800 || msg.skipped() > 1800)
				return {};
			return CollectorReport::Job{msg.id(), CollectorReport::Job::State(msg.state()), msg.started_ms(),
				msg.expires_ms(), msg.samples(), msg.skipped()};
		}
		void write_result(wire::CommandResult* msg, CommandResult const& value)
		{
			msg->set_ticket(value.ticket);
			msg->set_applied(value.applied);
			msg->set_detail(value.detail);
			if (value.sample) write_sample(msg->mutable_sample(), *value.sample);
		}
		std::optional<CommandResult> read_result(wire::CommandResult const& msg)
		{
			if (!msg.ticket() || !bounded(msg.detail(), 1024)) return {};
			CommandResult result{msg.ticket(), msg.applied(), msg.detail()};
			if (msg.has_sample())
			{
				result.sample = read_sample(msg.sample());
				if (!result.sample || !result.applied) return {};
			}
			return result;
		}
	} // namespace

	void write(wire::Request& out, ReportHealth const& report)
	{
		write_health(out.mutable_report_health(), report);
	}

	void write(wire::Request& out, ReadCollectors const& value)
	{
		auto* msg = out.mutable_read_collectors();
		msg->set_action(wire::ReadCollectors::Action(value.action));
		msg->set_seconds(value.seconds);
		msg->set_job(value.job);
	}
	void write(wire::Response& out, CollectorReport const& value)
	{
		auto* msg = out.mutable_collector_report();
		if (value.sample) write_sample(msg->mutable_sample(), *value.sample);
		if (value.watch) write_job(msg->mutable_watch(), *value.watch);
		for (auto const& job : value.jobs) write_job(msg->add_jobs(), job);
	}
	void write(wire::Request& out, ReadService const&)
	{
		out.mutable_read_service();
	}

	void write(wire::Request& out, SetLifetime const& change)
	{
		auto* msg = out.mutable_set_lifetime();
		if (change.idle_seconds) msg->set_idle_seconds(*change.idle_seconds);
	}
	void write(wire::Response& out, ServiceStatus const& status)
	{
		auto* msg = out.mutable_service_status();
		msg->set_epoch(status.epoch);
		msg->set_build(status.build);
		msg->set_pending_requests(status.pending_requests);
		msg->set_active_graphs(status.active_graphs);
		msg->set_desktops(status.desktops);
		msg->set_uptime_ms(status.uptime_ms);
		if (status.lifetime)
		{
			auto* policy = msg->mutable_lifetime();
			policy->set_unit_seconds(status.lifetime->unit_seconds);
			if (auto seconds = status.lifetime->override_seconds) policy->set_override_seconds(*seconds);
		}
		msg->set_http_queued(status.http_queued);
		msg->set_http_active(status.http_active);
		auto* market = msg->mutable_market();
		market->set_waiting(status.market.waiting);
		market->set_items(status.market.items);
		market->set_prices(status.market.prices);
		market->set_books(status.market.books);
		market->set_failed_books(status.market.failed_books);
		market->set_observed_ms(status.market.observed_ms);
		market->set_age_ms(status.market.age_ms);
		market->set_stale(status.market.stale);
		market->set_catalog_failed(status.market.catalog_failed);
		market->set_cache_write_failed(status.market.cache_write_failed);
		market->set_loading(status.market.loading);
		market->set_pricing(status.market.pricing);
		for (auto game : status.games) msg->add_games(wire::Game(game));
	}

	void write(wire::Request& out, ReadSession const& read)
	{
		out.mutable_read_session()->set_game(wire::Game(read.game));
	}

	void write(wire::Request& out, ReadIncidents const& read)
	{
		out.mutable_read_incidents()->set_game(wire::Game(read.game));
		out.mutable_read_incidents()->set_history(read.history);
	}

	void write(wire::Request& out, Command const& op)
	{
		write_command(out.mutable_command(), op);
	}

	void write(wire::Request& out, WatchCommand const& watch)
	{
		write_lease(out.mutable_watch_command()->mutable_owner(), watch.owner);
	}

	void write(wire::Request& out, CommandResult const& result)
	{
		write_result(out.mutable_command_result(), result);
	}

	void write(wire::Request& out, AttachDesktop const&)
	{
		out.mutable_attach_desktop();
	}

	void write(wire::Request& out, AttachGame const& attach)
	{
		auto* msg = out.mutable_attach_game();
		msg->set_game(wire::Game(attach.game));
		msg->set_pid(attach.process.pid);
		msg->set_start_ticks(attach.process.started);
	}

	std::expected<Request, Response> sessions_request(wire::Request& in)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_report_health())
		{
			auto value = read_health(in.report_health());
			if (!value) return reject(Fault::invalid);
			return Request{in.id(), std::move(*value)};
		}
		if (in.has_read_service()) return Request{in.id(), ReadService{}};
		if (in.has_set_lifetime())
		{
			SetLifetime change{};
			if (in.set_lifetime().has_idle_seconds()) change.idle_seconds = in.set_lifetime().idle_seconds();
			return Request{in.id(), change};
		}
		if (in.has_read_collectors())
		{
			auto const& msg = in.read_collectors();
			using Op = wire::ReadCollectors;
			if (!Op::Action_IsValid(msg.action()) || msg.action() == Op::UNKNOWN || msg.seconds() > 1800 ||
				(msg.action() == Op::START) != (msg.seconds() != 0) || !bounded(msg.job(), 64) ||
				(msg.action() == Op::NEXT || msg.action() == Op::STOP) != !msg.job().empty())
				return reject(Fault::invalid);
			return Request{in.id(), ReadCollectors{ReadCollectors::Action(msg.action()), msg.seconds(), msg.job()}};
		}
		if (in.has_read_session() && known_game(in.read_session().game()))
			return Request{in.id(), ReadSession{Game(in.read_session().game())}};
		if (in.has_read_incidents() && known_game(in.read_incidents().game()))
			return Request{in.id(), ReadIncidents{Game(in.read_incidents().game()), in.read_incidents().history()}};
		if (in.has_command())
		{
			auto value = read_command(in.command());
			if (!value || value->action == Action::sample_collectors) return reject(Fault::invalid);
			return Request{in.id(), std::move(*value)};
		}
		if (in.has_watch_command())
		{
			auto value = read_lease(in.watch_command().owner());
			if (!value) return reject(Fault::invalid);
			return Request{in.id(), WatchCommand{*value}};
		}
		if (in.has_command_result())
		{
			auto value = read_result(in.command_result());
			if (!value) return reject(Fault::invalid);
			return Request{in.id(), std::move(*value)};
		}
		if (in.has_attach_desktop()) return Request{in.id(), AttachDesktop{}};
		if (in.has_attach_game())
		{
			auto& msg = in.attach_game();
			if (!known_game(msg.game()) || msg.pid() <= 0 || !msg.start_ticks()) return reject(Fault::invalid);
			return Request{in.id(), AttachGame{Game(msg.game()), {msg.pid(), msg.start_ticks()}}};
		}
		return reject(Fault::invalid);
	}

	void write(wire::Response& out, GameLease const& lease)
	{
		write_lease(out.mutable_game_lease(), lease);
	}

	void write(wire::Response& out, Receipt const&)
	{
		out.mutable_receipt();
	}

	void write(wire::Response& out, Session const& session)
	{
		auto* msg = out.mutable_session();
		msg->set_game(wire::Game(session.game));
		msg->set_pid(session.process.pid);
		msg->set_start_ticks(session.process.started);
		if (session.health) write_health(msg->mutable_health(), *session.health);
	}

	void write(wire::Response& out, Incidents const& list)
	{
		auto* data = out.mutable_incidents();
		data->set_history(list.history);
		for (auto& issue : list.issues)
		{
			auto* row = data->add_issues();
			row->set_name(issue.name);
			row->set_build(issue.build);
			row->set_detail(issue.detail);
			row->set_first(issue.first);
			row->set_last(issue.last);
			row->set_count(issue.count);
			if (issue.resolved) row->set_resolved(*issue.resolved);
			for (auto& prior : issue.previous)
			{
				auto* sample = row->add_previous();
				sample->set_build(prior.build);
				sample->set_detail(prior.detail);
				sample->set_last(prior.last);
				sample->set_report(prior.report);
			}
		}
	}

	void write(wire::Response& out, Dispatch const& dispatch)
	{
		out.mutable_dispatch()->set_ticket(dispatch.ticket);
		write_command(out.mutable_dispatch()->mutable_command(), dispatch.command);
	}

	void write(wire::Response& out, CommandResult const& result)
	{
		write_result(out.mutable_command_result(), result);
	}

	void write(wire::Response& out, DesktopLease const& lease)
	{
		out.mutable_desktop_lease()->set_epoch(lease.epoch);
	}

	Result<Response> sessions_response(wire::Response& in)
	{
		if (in.has_game_lease())
		{
			auto lease = read_lease(in.game_lease());
			if (!lease) return fail(Errc::decode, "invalid game lease");
			return Response{in.id(), *lease};
		}
		if (in.has_receipt()) return Response{in.id(), Receipt{}};
		if (in.has_collector_report())
		{
			auto const& msg = in.collector_report();
			if (msg.jobs_size() > 20 || (msg.has_watch() && msg.jobs_size()))
				return fail(Errc::decode, "invalid collector jobs");
			CollectorReport value;
			if (msg.has_sample()) value.sample = read_sample(msg.sample());
			if (msg.has_watch()) value.watch = read_job(msg.watch());
			if (msg.has_sample() != bool(value.sample) || msg.has_watch() != bool(value.watch) ||
				bool(value.sample) != (!value.watch || value.watch->state == CollectorReport::Job::State::running))
				return fail(Errc::decode, "invalid collector report");
			for (auto const& entry : msg.jobs())
			{
				auto job = read_job(entry);
				if (!job) return fail(Errc::decode, "invalid collector job");
				value.jobs.push_back(std::move(*job));
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_service_status())
		{
			auto& msg = in.service_status();
			if (!msg.epoch() || msg.build().empty() || !bounded(msg.build(), 128) || msg.games_size() > 3)
				return fail(Errc::decode, "invalid service status");
			ServiceStatus value{
				msg.epoch(), msg.build(), msg.pending_requests(), msg.active_graphs(), msg.desktops(), {}};
			value.uptime_ms = msg.uptime_ms();
			if (msg.has_lifetime())
			{
				auto& policy = msg.lifetime();
				value.lifetime = WorkerLifetime{policy.unit_seconds(), {}};
				if (policy.has_override_seconds()) value.lifetime->override_seconds = policy.override_seconds();
			}
			value.http_queued = msg.http_queued();
			value.http_active = msg.http_active();
			auto const& market = msg.market();
			value.market = {market.waiting(), market.items(), market.prices(), market.books(), market.failed_books(),
				market.observed_ms(), market.age_ms(), market.stale(), market.catalog_failed(),
				market.cache_write_failed(), market.loading(), market.pricing()};
			std::set<Game> seen;
			for (auto id : msg.games())
			{
				if (!known_game(wire::Game(id)) || !seen.insert(Game(id)).second)
					return fail(Errc::decode, "invalid active games");
				value.games.push_back(Game(id));
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_session())
		{
			auto& msg = in.session();
			if (!known_game(msg.game()) || msg.pid() < 0 || (!msg.pid() && msg.has_health()))
				return fail(Errc::decode, "invalid game session");
			Session value{Game(msg.game()), {msg.pid(), msg.start_ticks()}, {}};
			if (msg.has_health())
			{
				value.health = read_health(msg.health());
				if (!value.health) return fail(Errc::decode, "invalid session evidence");
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_incidents())
		{
			Incidents value;
			value.history = in.incidents().history();
			unsigned open{}, resolved{}, samples{};
			for (auto& row : in.incidents().issues())
			{
				if (row.name().empty() || !bounded(row.name(), 128) || !bounded(row.build(), 128) ||
					!bounded(row.detail(), 1024) || !row.count() ||
					(!value.history && (row.has_resolved() || row.previous_size())) ||
					++(row.has_resolved() ? resolved : open) > 1024)
					return fail(Errc::decode, "invalid incident");
				auto& issue = value.issues.emplace_back(
					row.name(), row.build(), row.detail(), row.first(), row.last(), row.count());
				if (row.has_resolved()) issue.resolved = row.resolved();
				for (auto& sample : row.previous())
				{
					if (++samples > 512 || !bounded(sample.build(), 128) || !bounded(sample.detail(), 1024) ||
						!sample.report() || sample.report() >= issue.count ||
						(!issue.previous.empty() && sample.report() <= issue.previous.back().report))
						return fail(Errc::decode, "invalid incident evidence");
					issue.previous.emplace_back(sample.build(), sample.detail(), sample.last(), sample.report());
				}
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_dispatch())
		{
			auto value = read_command(in.dispatch().command());
			if (!value || value->wait_for_reader || !in.dispatch().ticket())
				return fail(Errc::decode, "invalid dispatch");
			return Response{in.id(), Dispatch{in.dispatch().ticket(), std::move(*value)}};
		}
		if (in.has_command_result())
		{
			auto value = read_result(in.command_result());
			if (!value) return fail(Errc::decode, "invalid control result");
			return Response{in.id(), std::move(*value)};
		}
		if (in.has_desktop_lease() && in.desktop_lease().epoch())
			return Response{in.id(), DesktopLease{in.desktop_lease().epoch()}};
		return fail(Errc::decode, "invalid sessions response");
	}
} // namespace retinue::service
