module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <utility>
#include <unistd.h>

module retinue.wf.health;
import retinue.document;
import retinue.player.archive;

namespace retinue::wf
{
	using namespace std::chrono_literals;

	bool Signals::after_reward() const
	{
		return relic && relic->type == warframe::Signal::selection && last_reward &&
		       relic->observed >= last_reward->observed && relic->observed - last_reward->observed < 23s;
	}

	void Signals::dismiss(Trigger const& opening)
	{
		if (opening.type != warframe::Signal::selection || relic != opening) return;
		relic.reset();
		dismissed = true;
	}

	void Signals::apply(warframe::DebugLine const& line)
	{
		auto type = line.signal();
		if (!type) return;
		Trigger trigger{*type, line.observed, line.timestamp};
		if (*type == warframe::Signal::console) console = trigger;
		else if (*type == warframe::Signal::dismiss_selection)
		{
			dismissed = false;
			if (!relic || relic->type != warframe::Signal::selection) return;
			// Input mappings can reset while the movie is still opening.
			auto guard = after_reward() ? 3500ms : 500ms;
			if (line.observed - relic->observed >= guard) relic.reset();
		}
		else if (*type == warframe::Signal::rewards)
		{
			if (last_reward && line.observed - last_reward->observed < 30s) return;
			dismissed = false;
			last_reward = trigger;
			relic = trigger;
		}
		else if (!dismissed && (!relic || relic->type != *type || line.observed - relic->observed >= 2s))
		{
			relic = trigger;
		}
	}

	bool GameEvents::advance(session::Running const& session, Time now)
	{
		auto stopped = [&](Error error)
		{
			stream_.reset();
			++status_.interruptions;
			signals_ = {};
			status_.active = false;
			status_.received = false;
			status_.error = error;
			retry_ = now + 10s;
			return true;
		};
		if (!stream_)
		{
			if (now < retry_) return false;
			auto opened = warframe::Events::start(session);
			if (!opened) return stopped(opened.error());
			stream_ = std::move(*opened);
			dropped_ = 0;
		}
		bool health_changed = false;
		// Preserve ordering before reducing to durable screen state. Never
		// retain or send the unsolicited text of a debug message.
		for (unsigned i = 0; i < 256; ++i)
		{
			auto line = stream_->next();
			if (!line) return stopped(line.error());
			if (!*line) break;
			++status_.lines;
			signals_.apply(**line);
			if (!status_.received)
			{
				status_.received = true;
				health_changed = true;
			}
		}
		auto started = stream_->started();
		if (started && *started && !status_.active)
		{
			status_.active = true;
			status_.error.reset();
			health_changed = true;
		}
		status_.queue = stream_->backlog();
		if (status_.queue.dropped_items != dropped_)
		{
			dropped_ = status_.queue.dropped_items;
			++status_.interruptions;
			signals_ = {};
			health_changed = true;
		}
		return health_changed;
	}

	void GameEvents::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (stream_) (void)poll.add(stream_->fd());
		else wake_at(until, retry_);
	}

	service::CollectorSample Snapshot::collectors() const
	{
		using namespace std::chrono;
		using Sample = service::CollectorSample;
		auto queue = [](auto const& q)
		{
			return Sample::Queue{q.items, q.bytes, q.peak_items, q.peak_bytes, q.dropped_items};
		};
		auto time = [](auto const& t)
		{
			return Sample::Timing{t.count, t.total_us, t.max_us};
		};
		auto const& s = report.stats;
		auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		return {std::uint64_t(now), report.sampling, report.updates, s.read_errors, s.candidates, s.candidate_bytes,
			queue(s.queue), time(s.interval), time(s.work), time(report.delay), time(report.decode), events.active,
			events.lines, queue(events.queue)};
	}

	std::string Snapshot::sources(std::optional<service::CaptureStatus> const& capture) const
	{
		using namespace std::chrono;
		if (!report.process) return {};
		auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		json::Document doc;
		json::Object out(doc, doc.root);
		auto game = out.object("game");
		game.flag("running", true);
		game.number("pid", report.process->pid);
		game.number("start_ticks", report.process->started);
		if (report.seed)
		{
			auto account = out.object("account");
			account.number("schema", 1);
			account.number("archimedea_seed", *report.seed);
			if (report.profile) account.text("equipment_build", report.profile->file.sha256);
			account.number("collected_at", now);
		}
		auto collector = out.object("collector");
		collector.number("companion_pid", getpid());
		collector.text("version", RETINUE_VERSION);
		collector.number("game_pid", report.process->pid);
		collector.number("session_generation", report.generation);
		collector.number("debug_output_lines_observed", events.lines);
		collector.number("debug_output_interruptions", events.interruptions);
		collector.flag("debug_output_active", events.active);
		collector.flag("inventory_active", report.sampling);
		collector.number("inventory_updates_observed", report.updates);
		collector.number("account_updates_observed", report.seed.has_value());
		collector.flag("game_metadata_active", metadata.active);
		collector.number("last_observed_at", now);
		if (report.received) collector.number("inventory_received_at", *report.received);
		if (metadata.received)
		{
			collector.number("game_metadata_received_at", *metadata.received);
			collector.text("game_metadata_source", metadata.cached ? "cache" : "executable");
		}
		if (report.discovery) collector.text("session_error", report.discovery->operation);
		if (events.error) collector.text("debug_output_error", events.error->operation);
		if (report.response) collector.text("inventory_error", report.response->operation);
		if (metadata.error) collector.text("game_metadata_error", metadata.error->operation);
		auto queue = [](auto row, auto const& q)
		{
			row.number("items", q.items);
			row.number("bytes", q.bytes);
			row.number("peak_items", q.peak_items);
			row.number("peak_bytes", q.peak_bytes);
			row.number("dropped_items", q.dropped_items);
		};
		queue(collector.object("debug_output_queue"), events.queue);
		auto pipeline = collector.object("inventory_pipeline");
		queue(pipeline.object("queue"), report.stats.queue);
		auto timing = [](auto row, auto const& t)
		{
			row.number("count", t.count);
			row.number("total_us", t.total_us);
			row.number("max_us", t.max_us);
		};
		timing(pipeline.object("work"), report.stats.work);
		timing(pipeline.object("interval"), report.stats.interval);
		timing(pipeline.object("decode"), report.decode);
		timing(pipeline.object("delay"), report.delay);
		pipeline.number("read_errors", report.stats.read_errors);
		if (report.stats.last_error) pipeline.text("last_read_error", report.stats.last_error->operation);
		pipeline.number("candidates", report.stats.candidates);
		pipeline.number("candidate_bytes", report.stats.candidate_bytes);
		if (capture)
		{
			auto request = out.object("capture");
			request.text("job", capture->job);
			request.text("state", capture->state);
			if (capture->expires_ms) request.number("expires_at", capture->expires_ms);
			if (capture->finished())
			{
				auto result = out.object("capture_result");
				result.text("job", capture->job);
				result.text("state", capture->state);
				result.text("directory", capture->directory);
				result.text("error", capture->error);
				result.number("elapsed_ms", capture->elapsed_ms);
				result.number("read_bytes", capture->read_bytes);
				result.number("written_bytes", capture->written_bytes);
			}
		}
		auto encoded = doc.encode();
		return encoded ? player::archive::sanitize(*encoded) : std::string{};
	}

	void ScreenChecks::scan_stopped(Error error)
	{
		// A task discarded with its game generation says nothing about the registry.
		if (error.code != Errc::cancelled) registry.observe(error, revision);
	}

	service::ReportHealth Snapshot::health(bool overlay, bool hud) const
	{
		service::ReportHealth result{RETINUE_VERSION, overlay, hud, {}};
		auto& checks = report.checks;
		auto add = [&](char const* key, std::optional<bool> ok, std::string_view detail = {})
		{
			result.checks.push_back({key, ok, std::string(detail)});
		};
		auto entry = [&](char const* key, Evidence const& data, std::string_view waiting = {})
		{
			if (data.absent_since) add(key, {}, waiting);
			else if (!data.checked) add(key, {});
			else add(key, !data.failing, data.failing && data.error ? data.error->operation : "");
		};
		if (events.error) add("game_events", false, events.error->operation);
		else if (events.active && events.received) add("game_events", true);
		else if (events.active) add("game_events", {}, "connected; waiting for game data");
		else add("game_events", {});
		if (metadata.error) add("equipment_pools", false, metadata.error->operation);
		else if (metadata.cached) add("equipment_pools", {}, "cache matches executable");
		else if (metadata.received) add("equipment_pools", true);
		else add("equipment_pools", {});
		entry("ui_bindings", checks.bindings);
		entry("native_inventory", checks.native, "waiting for inventory profile");
		entry("http_inventory", checks.http);
		entry("equipment_instances", checks.gear);
		entry("account", checks.account, "waiting for account profile");
		entry("relic_selection", screen.selection);
		entry("relic_rewards", screen.rewards);
		entry("relic_selection_ocr", panel.selection_ocr);
		entry("relic_rewards_ocr", panel.rewards_ocr);
		entry("ducat_bindings", screen.bindings);
		entry("ducat_registry", screen.registry, "waiting for game UI");
		entry("ducat_kiosk", screen.kiosk);
		entry("ducat_tooltip", screen.tooltip);
		entry("relic_recommendations", panel.recommendations);
		entry("relic_reward_data", panel.reward_data);
		entry("relic_reward_art", panel.reward_art);
		entry("ducat_inventory", panel.inventory);
		entry("ducat_match", panel.match);
		entry("ducat_market", panel.market);
		return result;
	}
} // namespace retinue::wf
