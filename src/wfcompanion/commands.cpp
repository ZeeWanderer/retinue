module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>

module retinue.wf.commands;

namespace retinue::wf
{
	using namespace std::chrono_literals;

	Commands::~Commands()
	{
		stop_.request_stop();
	}

	namespace
	{
		constexpr auto settle = 650ms;

	}
	void Commands::outcome(CaptureRequest const& request, CaptureResult const& result)
	{
		auto window = std::chrono::duration_cast<std::chrono::milliseconds>(request.end - request.start);
		status_.emplace(request.job, std::string(result.state), request.directory,
			result.error ? std::string(result.error->operation) : std::string{}, result.elapsed, result.read,
			result.written, request.timestamp + window.count());
		++revision_;
	}

	void Commands::cancel()
	{
		if (armed_) outcome(*armed_, {"cancelled", {}});
		armed_.reset();
		if (pending_) outcome(pending_->request, {"cancelled", {}});
		pending_.reset();
		if (active_) stop_.request_stop();
	}

	void Commands::interrupt()
	{
		cancel();
	}

	service::CommandResult Commands::apply(service::Dispatch const& job, Time now)
	{
		auto& op = job.command;
		if (op.game != service::Game::warframe) return {job.ticket, false, "wrong game"};
		using enum service::Action;
		switch (op.action)
		{
		case overlay_show: visibility_.overlay = true; break;
		case overlay_hide: visibility_.overlay = false; break;
		case hud_show: visibility_.hud = true; break;
		case hud_hide: visibility_.hud = false; break;
		case sample_collectors: return {job.ticket, false, "sampling requires a client"};
		case refresh_status: break;
		case cancel_capture: cancel(); break;
		case capture_rewards:
		{
			if (holding()) return {job.ticket, false, "capture already active"};
			if (!op.directory.starts_with('/') || op.directory.size() >= 4096 || op.directory.contains('\0'))
				return {job.ticket, false, "invalid capture directory"};
			auto timeout = std::chrono::milliseconds(op.timeout_ms ? op.timeout_ms : 1800000);
			auto timestamp = now_ms();
			auto id = std::to_string(::getpid()) + "-" + std::to_string(timestamp) + "-" + std::to_string(++sequence_);
			armed_.emplace(std::move(id), op.directory, now, now + timeout, timestamp);
			outcome(*armed_, {"armed", {}});
			return {job.ticket, true, armed_->job};
		}
		}
		return {job.ticket, true, {}};
	}

	void Commands::collect()
	{
		auto completed = capture_.take();
		if (!completed) return;
		if (*completed) outcome(*active_, **completed);
		else outcome(*active_, {"failed", completed->error()});
		active_.reset();
	}

	void Commands::start(compute::Executor& executor, Report const& report)
	{
		auto job = std::move(*pending_);
		pending_.reset();
		if (!report.session || !report.session->game || report.session->game->process != report.process)
			return outcome(job.request, {"cancelled", Error{Errc::cancelled, "game unavailable"}});
		// Capture cancellation must still report the job's elapsed time and bytes.
		stop_ = std::stop_source{};
		compute::Graph graph;
		auto result = graph.blocking([job, game = *report.session->game, generation = report.generation,
										 profile = report.profile, cancel = stop_.get_token()](std::stop_token)
			{ return record(job.request, job.opening, game, generation, profile.get(), cancel); });
		if (auto ok = capture_.start(executor, std::move(graph), result); !ok)
			return outcome(job.request, {"failed", ok.error()});
		active_ = std::move(job.request);
		outcome(*active_, {"capturing", {}});
	}

	void Commands::advance(compute::Executor& executor, Report const& report, Signals const& signals, Time now)
	{
		started_ |= report.process.has_value();
		collect();
		if (armed_)
		{
			auto& reward = signals.last_reward;
			if (reward && reward->observed >= armed_->start && reward->observed < armed_->end)
			{
				outcome(*armed_, {"triggered", {}});
				if (pending_ || active_) outcome(*armed_, {"failed", Error{Errc::invalid, "capture already running"}});
				else pending_.emplace(std::move(*armed_), *reward);
				armed_.reset();
			}
			else if (now >= armed_->end)
			{
				outcome(*armed_, {"expired", {}});
				armed_.reset();
			}
		}
		if (pending_ && now >= pending_->opening.observed + settle) start(executor, report);
	}

	void Commands::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (armed_) wake_at(until, armed_->end);
		if (pending_) wake_at(until, pending_->opening.observed + settle);
		capture_.watch(poll);
	}

	bool Commands::holding() const
	{
		return armed_ || pending_ || active_;
	}

	Presence Commands::presence(
		Report const& report, EventStatus const& events, bool connected, std::string_view version) const
	{
		bool startup = false;
#ifndef NDEBUG
		startup = !started_ && !report.process;
#endif
		return {report.process ? report.process : report.launcher, visibility_.overlay,
			visibility_.hud.value_or(startup), !report.process && bool(report.launcher), connected, events.active,
			report.sampling, version, events.lines};
	}
} // namespace retinue::wf
