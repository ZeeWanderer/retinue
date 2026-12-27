module;

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

module retinue.wf.screens;

namespace retinue::wf
{
	using namespace std::chrono_literals;
	namespace display = warframe::ui;

	void ScreenSample::reconcile(std::optional<Opening> const& requested)
	{
		// A movie scan may finish after a different panel opened. Keep its
		// diagnostics, but only display labels for the live opening.
		if (relic && relic->opening != requested) relic.reset();
		pending_reward.reset();
		if (!relic && requested && requested->type == warframe::Signal::rewards) pending_reward = requested;
	}

	void ScreenSample::accept(display::KioskState state, Time now)
	{
		kiosk = std::move(state);
		valid_until = now + 350ms;
	}

	bool ScreenSample::expire(Time now)
	{
		if (!kiosk.hover || now < valid_until) return false;
		kiosk.hover.reset();
		return true;
	}

	struct Screens::Reader
	{
		session::Loaded game;
		std::shared_ptr<Profile const> profile;
		display::Kiosk paths;
		ScreenSample sample;
		std::optional<Opening> requested;
		unsigned misses{};
		Evidence* failed{};

		explicit Reader(Report const& report) : game(*report.session->game), profile(report.profile)
		{
			auto& geometry = profile->fields.geometry;
			if (geometry) sample.checks.bindings.observe({}, sample.checks.revision);
			else sample.checks.bindings.observe(geometry.error(), sample.checks.revision);
		}

		void failure(Evidence& source, Error error)
		{
			if (failed != &source)
			{
				failed = &source;
				misses = 0;
			}
			if (++misses >= 3) source.observe(error, sample.checks.revision);
		}

		void identify(RelicLabels labels)
		{
			auto& result =
				labels.opening.type == warframe::Signal::selection ? sample.checks.selection : sample.checks.rewards;
			if (labels.error && Clock::now() - labels.opening.observed < 650ms) return;
			result.observe(labels.error, sample.checks.revision);
			sample.relic = std::move(labels);
		}

		void read(bool expect_ui, std::stop_token stop)
		{
			auto& checks = sample.checks;
			auto& fields = profile->fields;
			bool opening = requested && !sample.relic;
			auto unavailable = [&](Error error)
			{
				failure(checks.registry, error);
				if (opening) identify({*requested, {}, {}, error});
			};
			auto memory = session::Observation::live(game, {500ms, 128ull << 20, 0, stop});
			if (!memory) return unavailable(memory.error());
			display::Reader reader{*memory, game.base, *fields.display};
			auto registry = reader.scan_registry();
			if (!registry) return unavailable(registry.error());
			if (registry->movies.empty())
			{
				failed = nullptr;
				Error missing{Errc::decode, "no movies in Flash registry"};
				checks.registry.absent(Clock::now(), expect_ui || requested.has_value(), missing, checks.revision);
				if (opening) identify({*requested, {}, {}, missing});
				return;
			}
			checks.registry.observe({}, checks.revision);

			if (opening)
			{
				RelicLabels outcome{*requested, {}, {}, {}};
				if (requested->type == warframe::Signal::selection)
				{
					auto data = reader.selection(registry->movies);
					if (data) outcome.era = data->era;
					else outcome.error = data.error();
				}
				else
				{
					auto data = reader.rewards(registry->movies);
					if (data) outcome.names = std::move(data->names);
					else outcome.error = data.error();
				}
				identify(std::move(outcome));
			}
			if (!fields.geometry) return;
			auto current = paths.observe(reader, *fields.geometry, *registry);
			if (paths.passed_gate()) checks.kiosk.observe({}, checks.revision);
			if (!current) return failure(paths.passed_gate() ? checks.tooltip : checks.kiosk, current.error());
			if (current->hover) checks.tooltip.observe({}, checks.revision);
			failed = nullptr;
			sample.accept(std::move(*current), Clock::now());
		}

		Result<ScreenSample> run(std::optional<Opening> opening, bool expect_ui, std::stop_token stop)
		{
			if (opening != requested)
			{
				requested = opening;
				sample.relic.reset();
			}
			read(expect_ui, stop);
			if (session::identify(game.process.pid) != game.process)
				return fail(Errc::cancelled, "game changed during screen observation");
			sample.expire(Clock::now());
			return sample;
		}
	};

	void Screens::reset()
	{
		scan_.reset();
		recognition_.reset();
		recovery_ = {};
		reader_.reset();
		refresh_ = false;
		due_ = {};
		latest_ = {};
		requested_.reset();
		console_.reset();
		unavailable_ = false;
		retry_ = {};
	}

	void Screens::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (recognition_.busy()) recognition_.watch(poll);
		if (recovery_.due) wake_at(until, *recovery_.due);
		if (scan_.busy()) scan_.watch(poll);
		else if (reader_) wake_at(until, due_);
		else if (retry_ != Time{}) wake_at(until, retry_);
		if (latest_.kiosk.hover) wake_at(until, latest_.valid_until);
	}

	bool Screens::advance(
		compute::Executor& executor, Report const& report, Signals const& signals, PanelChecks& checks, Time now)
	{
		bool changed = latest_.expire(now);
		if (signals.relic != requested_)
		{
			recognition_.reset();
			recovery_ = {};
		}
		if (signals.relic != requested_ || signals.console != console_)
		{
			requested_ = signals.relic;
			console_ = signals.console;
			refresh_ = true;
			changed = true;
		}
		if (report.profile && !unavailable_) changed |= sample(executor, report, now);
		latest_.reconcile(requested_);
		if (!requested_) return changed;
		if (requested_->type == warframe::Signal::rewards && now >= requested_->observed + reward_lifetime)
		{
			recognition_.reset();
			recovery_ = {};
			return changed;
		}
		if (latest_.relic && !latest_.relic->error && (!latest_.relic->from_ocr || recovery_.result))
		{
			recognition_.reset();
			recovery_.due.reset();
			return changed;
		}
		if (!report.profile || unavailable_ || latest_.relic || retry_ > now || recovery_.result ||
			recognition_.busy() || recovery_.due)
			changed |= recover(executor, signals, checks, now);
		return changed;
	}

	bool RelicRecovery::retry(Opening const& opening, Time now)
	{
		if (retried || (result && result->opening != opening)) return false;
		bool reward = opening.type == warframe::Signal::rewards;
		auto next = now + (reward ? 1500ms : 1s);
		if (reward && next >= opening.observed + reward_lifetime) return false;
		retried = true;
		result.reset();
		due = next;
		return true;
	}

	bool RelicRecovery::complete(Signals const& signals, Result<RelicLabels> labels, PanelChecks& checks, Time now)
	{
		if (!signals.relic || (labels && labels->opening != signals.relic)) return false;
		auto const& opening = *signals.relic;
		due.reset();
		if (!labels && labels.error().code != Errc::cancelled && retry(opening, now)) return false;
		auto& check = opening.type == warframe::Signal::selection ? checks.selection_ocr : checks.rewards_ocr;
		if (labels)
		{
			check.observe({}, checks.revision);
			result = std::move(*labels);
		}
		else
		{
			check.observe(labels.error(), checks.revision);
			if (labels.error().code != Errc::cancelled && signals.after_reward() && !signals.last_era.empty())
				result = RelicLabels{opening, signals.last_era, {}, {}, true};
			else result = RelicLabels{opening, {}, {}, labels.error(), true};
		}
		return true;
	}

	bool Screens::recover(compute::Executor& executor, Signals const& signals, PanelChecks& checks, Time now)
	{
		// Keep native diagnostics even when a screenshot supplies usable labels.
		// No window capture or child-process wait on the event owner.
		auto opening = *requested_;
		bool changed = false;
		if (auto result = recognition_.take()) changed = recovery_.complete(signals, std::move(*result), checks, now);
		if (!recovery_.result && !recognition_.busy())
		{
			auto ready = recovery_.due.value_or(opening.observed + 650ms);
			if (now < ready) recovery_.due = ready;
			else
			{
				recovery_.due.reset();
				compute::Graph graph;
				auto result = graph.blocking([opening](std::stop_token stop)
					{ return recognize(opening, std::getenv("WFCOMPANION_RELIC_SCREENSHOT"), stop); });
				if (auto ok = recognition_.start(executor, std::move(graph), result); !ok)
					changed = recovery_.complete(signals, std::unexpected(ok.error()), checks, now);
			}
		}
		latest_.relic = recovery_.result;
		latest_.reconcile(requested_);
		return changed;
	}

	bool Screens::sample(compute::Executor& executor, Report const& report, Time now)
	{
		bool changed = false;
		auto stopped = [&](Error error)
		{
			scan_.reset();
			reader_.reset();
			latest_.kiosk = {};
			latest_.relic.reset();
			latest_.pending_reward.reset();
			latest_.checks.scan_stopped(error);
			retry_ = now + 5s;
			return true;
		};
		if (!reader_)
		{
			if (now < retry_) return changed;
			if (auto& layout = report.profile->fields.display; !layout)
			{
				latest_.checks.bindings.observe(layout.error(), latest_.checks.revision);
				latest_.pending_reward.reset();
				unavailable_ = true;
				return true;
			}
			reader_ = std::make_shared<Reader>(report);
			refresh_ = true;
		}
		if (auto result = scan_.take())
		{
			if (!*result) return stopped(result->error());
			latest_ = std::move(**result);
			latest_.expire(now);
			due_ = now + ((latest_.kiosk.open || (requested_ && !latest_.relic)) ? 100ms : 1s);
			changed = true;
		}
		if (!scan_.busy() && (refresh_ || now >= due_))
		{
			refresh_ = false;
			compute::Graph graph;
			bool expect_ui = report.seed || report.inventory.baseline || console_;
			auto next = graph.blocking([reader = reader_, opening = requested_, expect_ui](std::stop_token stop)
				{ return reader->run(opening, expect_ui, stop); });
			if (auto ok = scan_.start(executor, std::move(graph), next); !ok) return stopped(ok.error());
		}
		return changed;
	}
} // namespace retinue::wf
