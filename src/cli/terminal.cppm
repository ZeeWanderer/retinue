module;
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.cli.terminal;
import retinue.cli.logs;
import retinue.tools.output;
import retinue.tools.builds;

namespace retinue::cli
{
	using namespace service;

	export void print(Notifications const& state)
	{
		auto name = state.mode == Mode::off ? "off" : state.mode == Mode::persistent ? "persistent" : "session";
		std::printf("Fissure notifications: %s\n", name);
	}

	std::string local_time(std::uint64_t ms, char const* format);

	export void print(FoundryView const& view)
	{
		if (view.offline_at_ms)
			std::printf("Offline inventory: %s\n", local_time(view.offline_at_ms, "%Y-%m-%d %H:%M").c_str());
		auto size = view.catalog->items.size();
		if (view.covered) std::printf("Ingredients covered: %u of %zu recipes\n", *view.covered, size);
		else std::printf("Foundry: %zu recipes; inventory not observed\n", size);
	}

	std::string local_time(std::uint64_t ms, char const* format)
	{
		auto seconds = std::time_t(ms / 1000);
		std::tm local{};
		char text[32]{};
		if (!localtime_r(&seconds, &local) || !std::strftime(text, sizeof(text), format, &local)) return "?";
		return text;
	}

	export void print(Calendar const& calendar)
	{
		if (calendar.items.empty())
		{
			std::puts("No scheduled activities");
			return;
		}
		for (auto& item : calendar.items)
		{
			auto time = item.phase == "upcoming" ? item.starts_ms : item.expiry_ms;
			auto when = item.phase == "upcoming" ? "from" : "until";
			std::puts(std::format(
				"{:<22} {:<10} {} {}  {}", item.name, item.phase, when, local_time(time, "%a %H:%M"), item.node)
					.c_str());
		}
	}

	export void print(ExileSession const& session)
	{
		if (session.historical)
			std::printf(
				"Offline observation: %s\n", local_time(session.latest->observed_ms, "%Y-%m-%d %H:%M:%S").c_str());
		else if (!session.lease)
		{
			std::puts("Companion not connected");
			return;
		}
		if (!session.latest)
		{
			std::puts("Waiting for a game observation");
			return;
		}
		if (!session.historical)
			std::printf("Observed: %s\n", local_time(session.latest->observed_ms, "%Y-%m-%d %H:%M:%S").c_str());
		if (auto& origin = session.latest->process)
			std::puts(std::format("Process: {} ({})", origin->pid, origin->executable).c_str());
		auto* sample = std::get_if<poe2::state::Snapshot>(&session.latest->reading);
		if (!sample)
		{
			std::printf("Observation failed: %s\n", std::get<std::string>(session.latest->reading).c_str());
			return;
		}
		std::printf("Scene: %s\n", sample->scene.c_str());
		if (auto& area = sample->area)
			std::printf("Area: %s\nIn town: %s\n", area->name.c_str(), area->town ? "yes" : "no");
		if (auto& player = sample->player)
		{
			std::printf("Character: %s (level %u)\n", player->name.c_str(), player->level);
			if (player->profession) std::printf("Class: %s\n", player->profession->c_str());
			if (player->life) std::printf("Life: %d\n", *player->life);
			if (player->experience) std::printf("XP: %u\n", *player->experience);
			if (player->gold) std::printf("Gold: %d\n", *player->gold);
		}
		if (auto& party = sample->social)
		{
			if (auto& local = party->local)
				std::printf(
					"Observed account: %s\nObserved league: %s\n", local->account.c_str(), local->league.c_str());
			std::printf("Party members: %zu\n", party->members.size());
		}
		if (session.identity && (!sample->social || !sample->social->local))
			std::printf("League: %s\n", session.identity->league.c_str());
		if (auto& entities = sample->entities)
			std::printf("Nearby entities: %zu\nUnique monsters: %zu\n", entities->count, entities->unique.size());
		if (!sample->panels.empty())
		{
			std::puts("Panels:");
			for (auto& [name, visible] : sample->panels)
				std::printf("  %s: %s\n", name.c_str(), !visible ? "unknown" : *visible ? "open" : "closed");
		}
		if (auto& progress = session.progress)
		{
			auto& totals = progress->session;
			std::puts(std::format("Session: {}s, {} deaths", totals.elapsed_ms / 1000, totals.deaths).c_str());
			if (totals.net_xp) std::puts(std::format("Net XP: {:+}", *totals.net_xp).c_str());
			if (totals.net_gold) std::puts(std::format("Net gold: {:+}", *totals.net_gold).c_str());
			if (progress->xp_per_hour) std::puts(std::format("XP/hour: {}", *progress->xp_per_hour).c_str());
			if (progress->eta_seconds) std::puts(std::format("Next level: {}s", *progress->eta_seconds).c_str());
		}
		for (auto& issue : sample->issues) std::printf("%s: %s\n", issue.field.c_str(), issue.reason.c_str());
	}

	std::string event_value(ExileEvent::Value const& value)
	{
		return std::visit(
			[]<class T>(T const& v) -> std::string
			{
				if constexpr (std::is_same_v<T, std::monostate>) return "?";
				else if constexpr (std::is_same_v<T, poe2::state::Zone>) return v.name;
				else return std::format("{}", v);
			},
			value);
	}

	export void print(tools::Events const& batch)
	{
		if (batch.offline_at_ms)
			std::printf("Offline events through %s\n", local_time(batch.offline_at_ms, "%Y-%m-%d %H:%M:%S").c_str());
		else if (!batch.connected)
		{
			std::puts("Companion not connected");
			return;
		}
		if (batch.gap) std::puts("Event history interrupted");
		if (batch.items.empty()) std::puts("No recent events");
		for (auto& event : batch.items)
			std::puts(std::format("{}  {:<14} {}{}{} -> {}", local_time(event.observed_ms, "%H:%M:%S"),
				tools::name(event.kind), event.subject, event.subject.empty() ? "" : ": ", event_value(event.before),
				event_value(event.after))
					.c_str());
	}

	export void print(Fissures const& state)
	{
		if (state.items.empty()) std::puts("No active fissures");
		else std::puts("Until  Tier      Mission             Location");
		for (auto& item : state.items)
		{
			std::printf("%-5s  %-8s  %-18s  %s%s\n", local_time(item.expiry_ms, "%H:%M").c_str(), item.tier.c_str(),
				item.mission.c_str(), item.node.c_str(), item.hard ? "  (Steel Path)" : "");
		}
	}

	export void print(KnowledgeReceipt const& receipt)
	{
		std::puts(std::format("Refreshed {}", tools::source(receipt.source).description).c_str());
	}

	export void print(CollectorReport const& report)
	{
		auto job = [](CollectorReport::Job const& j)
		{
			std::puts(std::format(
				"Watch {}: {} ({} samples, {} skipped)", j.id, tools::watch_state(j.state), j.samples, j.skipped)
					.c_str());
		};
		if (report.watch) job(*report.watch);
		if (report.sample)
		{
			auto const& s = *report.sample;
			std::puts(std::format("{}  Inventory {}: {} updates, {} read errors, {} candidates ({} bytes)",
				local_time(s.observed_ms, "%H:%M:%S"), s.active ? "active" : "idle", s.updates, s.read_errors,
				s.candidates, s.candidate_bytes)
					.c_str());
			auto timing = [](char const* name, CollectorSample::Timing const& t)
			{
				if (t.count)
					std::puts(std::format("  {}: {} samples, {:.2f} ms mean, {:.2f} ms peak", name, t.count,
						double(t.total_us) / double(t.count) / 1000.0, double(t.max_us) / 1000.0)
							.c_str());
			};
			auto queue = [](CollectorSample::Queue const& q)
			{
				std::puts(std::format("  Queue: {} items / {} bytes, peak {} items / {} bytes, {} dropped", q.items,
					q.bytes, q.peak_items, q.peak_bytes, q.dropped_items)
						.c_str());
			};
			timing("Poll interval", s.interval);
			timing("Poll work", s.work);
			timing("Queue delay", s.delay);
			timing("Decode", s.decode);
			queue(s.queue);
			std::puts(
				std::format("Debug output {}: {} lines", s.debug_active ? "active" : "idle", s.debug_lines).c_str());
			queue(s.debug_queue);
		}
		for (auto const& j : report.jobs) job(j);
	}

	export void print(ServiceStatus const& status)
	{
		std::printf("Daemon %s · %u pending requests, %u active graphs, %u desktops\n", status.build.c_str(),
			status.pending_requests, status.active_graphs, status.desktops);
		std::puts(std::format(
			"Uptime: {} s  HTTP: {} queued, {} active", status.uptime_ms / 1000, status.http_queued, status.http_active)
				.c_str());
		if (status.lifetime)
		{
			auto seconds = status.lifetime->seconds();
			auto policy = seconds ? std::format("exit after {} s idle", seconds) : "resident";
			std::puts(std::format(
				"Lifetime: {} ({})", policy, status.lifetime->override_seconds ? "this run" : "unit default")
					.c_str());
		}
		auto const& m = status.market;
		auto age =
			m.observed_ms ? std::format("{} s old{}", m.age_ms / 1000, m.stale ? ", stale" : "") : "not resident";
		std::puts(std::format("Warframe Market: {} waiting, {} items ({}), {} prices, {} books, {} failed books",
			m.waiting, m.items, age, m.prices, m.books, m.failed_books)
				.c_str());
		if (m.loading) std::puts("  Loading catalog");
		if (m.pricing) std::puts("  Reading prices");
		if (m.catalog_failed) std::puts("  Last catalog refresh failed");
		if (m.cache_write_failed) std::puts("  Last cache write failed");
		std::printf("Games:");
		if (status.games.empty()) std::printf(" none");
		for (auto game : status.games) std::printf(" %s", tools::name(game).data());
		std::puts("");
	}

	export void print(Session const& current)
	{
		if (!current.process.pid)
		{
			std::puts("Companion not connected");
			return;
		}
		std::printf("Game PID: %d\n", current.process.pid);
		if (!current.health)
		{
			std::puts("No companion report yet");
			return;
		}
		auto& health = *current.health;
		std::printf("Companion: %s\nOverlay: %s\nHUD: %s\n", health.build.c_str(), health.overlay ? "on" : "off",
			health.hud ? "on" : "off");
		if (health.capture)
		{
			auto& capture = *health.capture;
			std::printf("Capture: %s (%s)\n", capture.state.c_str(), capture.directory.c_str());
			if (capture.expires_ms && capture.state == "armed")
				std::printf("Armed until: %s\n", local_time(capture.expires_ms, "%Y-%m-%d %H:%M:%S %z").c_str());
			if (!capture.error.empty()) std::puts(capture.error.c_str());
		}
	}

	export std::string incident_detail(Incidents::Issue const& issue)
	{
		auto last = local_time(issue.last * 1000, "%Y-%m-%d %H:%M:%S %z");
		auto summary =
			std::format("{}; {} report{}; last {}", issue.build, issue.count, issue.count == 1 ? "" : "s", last);
		if (issue.detail.empty()) return summary;
		return std::format("{} ({})", issue.detail, summary);
	}

	export void print(Incidents const& history)
	{
		if (history.issues.empty()) std::puts(history.history ? "No recorded incidents" : "No unresolved incidents");
		for (auto& issue : history.issues)
		{
			if (!history.history)
			{
				std::puts(std::format("{}: {}", issue.name, incident_detail(issue)).c_str());
				continue;
			}
			auto timestamp = [](std::uint64_t seconds)
			{
				return local_time(seconds * 1000, "%Y-%m-%d %H:%M:%S %z");
			};
			std::puts(
				std::format("[{}] {}: {}", issue.resolved ? "resolved" : "open", issue.name, incident_detail(issue))
					.c_str());
			if (issue.count > 1) std::puts(std::format("  First: {}", timestamp(issue.first)).c_str());
			for (auto& sample : issue.previous)
				std::puts(std::format(
					"  Report {} at {} ({}): {}", sample.report, timestamp(sample.last), sample.build, sample.detail)
						.c_str());
			if (issue.resolved) std::puts(std::format("  Resolved: {}", timestamp(*issue.resolved)).c_str());
		}
	}

	export void print(Sale const& sale)
	{
		auto price = sale.platinum ? std::format("{} platinum", *sale.platinum) : "no listing";
		std::printf("%s: %s\n", sale.slug.c_str(), price.c_str());
	}

	export void print(Builds const& builds)
	{
		if (builds.groups.empty()) std::puts("No saved groups");
		for (auto& group : builds.groups)
		{
			std::puts(std::format("{}  {}  r{}  {} builds  {}{}", group.id, group.name, group.revision, group.members,
				group.definition, group.plan_stamp ? std::format("  plan {}", group.plan_stamp) : "")
					.c_str());
		}
		if (!builds.next.empty()) std::printf("Next: --after %s\n", builds.next.c_str());
	}

	export void print(FormaPlan const& plan)
	{
		auto cost = plan.builds.empty() ? "" : std::format(", {} Forma", plan.cost);
		std::puts(std::format("{}{}", tools::name(plan.status), cost).c_str());
		if (plan.plan_stamp) std::puts(std::format("Plan {} ({})", plan.plan_stamp, tools::name(plan.basis)).c_str());
		if (!plan.detail.empty()) std::puts(plan.detail.c_str());
		for (auto& w : plan.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
		for (auto& action : plan.operations)
		{
			if (action.swap_with.empty()) std::printf("  %s: %s\n", action.slot.c_str(), action.polarity.c_str());
			else std::printf("  Swap %s with %s\n", action.slot.c_str(), action.swap_with.c_str());
		}
		for (auto& fit : plan.builds)
		{
			std::printf("%s: %u/%u\n", (fit.title.empty() ? fit.member : fit.title).c_str(), fit.used, fit.capacity);
			for (auto& mod : fit.assignments)
			{
				std::printf("  %s", mod.slot.c_str());
				if (!mod.name.empty()) std::printf(": %s", mod.name.c_str());
				if (mod.rank) std::printf(" (rank %u)", *mod.rank);
				if (!mod.source.empty() && mod.source != mod.slot) std::printf(" from %s", mod.source.c_str());
				std::printf(" [%s]\n", mod.polarity.c_str());
			}
			for (auto& a : fit.arcanes)
				std::puts(("  " + a.name + (a.rank ? std::format(" (rank {})", *a.rank) : "")).c_str());
		}
	}

	export void print(BuildStats const& stats)
	{
		std::printf("%s: %s\n%s\n", stats.target.c_str(), stats.profile.c_str(), stats.rules.c_str());
		for (auto& input : stats.bindings)
		{
			std::printf("%s: %s", input.slot.c_str(), input.definition.c_str());
			if (!input.instance.empty()) std::printf(" (%s)", input.instance.c_str());
			if (input.config) std::printf(" config %u", *input.config);
			if (input.unmodded) std::printf(" unmodded");
			std::putchar('\n');
		}
		for (auto& condition : stats.conditions)
			std::printf("%s: %u/%u%s%s\n", condition.key.c_str(), condition.selected, condition.limit,
				condition.automatic ? " (automatic)" : "", condition.enabled ? "" : " (unavailable)");
		for (auto& note : stats.excluded) std::printf("Excluded: %s\n", note.c_str());
		for (auto& state : stats.states)
		{
			std::puts(tools::name(state.mode).data());
			for (auto& source : state.sources)
			{
				std::printf("  %s", source.key.c_str());
				for (auto& key : source.depends_on) std::printf(" <- %s", key.c_str());
				for (auto& value : source.metrics) std::printf("  %s=%.6g", value.name.c_str(), value.value);
				std::putchar('\n');
			}
			for (auto& metric : state.metrics)
				std::puts(std::format("  {}: {:.6g}", metric.name, metric.value).c_str());
		}
	}

	void print_field(std::string_view value)
	{
		for (unsigned char c : value) std::putchar(c < 32 || c == 127 ? ' ' : c);
	}

	export void print(LogReport const& report)
	{
		print_field(report.application);
		std::fputs(": ", stdout);
		print_field(report.path);
		std::putchar('\n');
		auto& result = report.result;
		if (!result)
		{
			std::puts(std::format("  Error: {}", result.error().operation).c_str());
			return;
		}
		if (!result->bytes) std::puts("  Log not found");
		else if (result->truncated()) std::puts("  Limited to the last 1 MiB");
		if (result->bytes && result->entries.empty()) std::puts("  No complete entries");
		for (auto& event : result->entries)
		{
			auto* root = yyjson_doc_get_root(event.get());
			auto field = [&](char const* key, std::string_view fallback = {})
			{
				auto* value = yyjson_obj_get(root, key);
				return yyjson_is_str(value) ? std::string_view(yyjson_get_str(value), yyjson_get_len(value)) : fallback;
			};
			std::fputs("  ", stdout);
			if (auto* time = yyjson_obj_get(root, "timestamp_ms"); yyjson_is_uint(time))
				std::printf("%s ", local_time(yyjson_get_uint(time), "%Y-%m-%d %H:%M:%S %z").c_str());
			if (auto level = field("level"); !level.empty())
			{
				print_field(level);
				std::putchar(' ');
			}
			if (auto name = field("event"); !name.empty())
			{
				print_field(name);
				std::fputs(": ", stdout);
			}
			print_field(field("message", "[redacted]"));
			std::putchar('\n');
		}
	}

	export void print(DatasetPage const& page)
	{
		if (page.stale_observed_ms)
			std::puts(std::format(
				"Stale data from {} (provider unavailable)", local_time(page.stale_observed_ms, "%Y-%m-%d %H:%M:%S %z"))
					.c_str());
		for (unsigned i = 0; i < page.fields.size(); ++i) std::printf("%s%s", i ? "\t" : "", page.fields[i].c_str());
		std::puts("");
		for (auto& row : page.rows)
		{
			for (unsigned i = 0; i < row.size(); ++i)
			{
				if (i) std::putchar('\t');
				std::visit(
					[]<class T>(T const& value)
					{
						if constexpr (std::is_same_v<T, std::monostate>) std::putchar('-');
						else if constexpr (std::is_same_v<T, std::string>) print_field(value);
						else if constexpr (std::is_same_v<T, DatasetPage::Json>)
							std::fputs(value.bytes.c_str(), stdout);
						else std::fputs(std::format("{}", value).c_str(), stdout);
					},
					row[i]);
			}
			std::puts("");
		}
		if (page.rows.size() < page.total) std::printf("%zu of %u rows\n", page.rows.size(), page.total);
	}
} // namespace retinue::cli
