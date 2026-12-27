module;

#include <args.hxx>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utf8_range.h>
#include <yyjson.h>

export module retinue.inspect.warframe.events;
import retinue.inspect.commands;
import retinue.inspect.output;
import retinue.inspect.process;
import retinue.signals;
import retinue.warframe.events;
import retinue.warframe.process;

namespace retinue::inspect
{
	namespace
	{
		using namespace std::chrono;
		using session::Poll;

		char const* name(warframe::Signal signal)
		{
			using enum warframe::Signal;
			switch (signal)
			{
			case rewards: return "relic_rewards";
			case selection: return "relic_suggestions";
			case dismiss_selection: return "close_relic_suggestions";
			case console: return "ui_console_open";
			}
			return nullptr;
		}

		std::string display_text(std::string_view raw)
		{
			std::string result;
			while (!raw.empty())
			{
				auto valid = utf8_range_ValidPrefix(raw.data(), raw.size());
				result.append(raw.substr(0, valid));
				raw.remove_prefix(valid);
				if (raw.empty()) break;
				result += "\xef\xbf\xbd";
				raw.remove_prefix(1);
			}
			return result;
		}

		Status emit(int pid, Poll::Clock::time_point start, warframe::DebugLine const& line)
		{
			Record out;
			out.number("game_pid", pid);
			out.number("observed_at_unix_ms", duration_cast<milliseconds>(line.timestamp.time_since_epoch()).count());
			out.number("observed_after_ms", duration_cast<milliseconds>(line.observed - start).count());
			out.number("windows_pid", line.sender);
			if (auto signal = line.signal()) out.field("event", name(*signal));
			auto message = display_text(line.message);
			yyjson_mut_obj_add_strn(out.doc, out.root, "message", message.data(), message.size());
			return out.print("event", "game.events");
		}

		Status watch_events(milliseconds duration, unsigned limit, std::optional<int> selected, int stop)
		{
			auto state = session::discover(warframe::policy(), selected);
			if (!state) return std::unexpected(state.error());
			if (!state->game) return fail(Errc::invalid, "Warframe is not running");
			auto file = session::fingerprint(*state->game);
			if (!file) return std::unexpected(file.error());
			auto pid = state->game->process.pid;
			auto events = warframe::Events::start(*state);
			if (!events) return std::unexpected(events.error());
			Poll poll;
			auto ready = poll.add((*events)->fd());
			auto cancelled = poll.add(stop);
			if (auto status = poll.wait(); !status) return status;
			if (poll.readable(cancelled)) return {};
			auto listening = (*events)->started();
			if (!listening) return std::unexpected(listening.error());
			if (!*listening) return fail(Errc::io, "event source did not start");
			auto start = **listening;
			auto deadline = start + duration;
			Record first;
			executable_identity(first, first.root, *state->game, *file);
			if (auto status = first.print("start", "game.events"); !status) return status;
			unsigned count = 0;
			Status result;
			while (count < limit && Poll::Clock::now() < deadline)
			{
				result = poll.wait(deadline);
				if (!result || poll.readable(cancelled) || !poll.readable(ready)) break;
				auto line = (*events)->next();
				if (!line)
				{
					result = std::unexpected(line.error());
					break;
				}
				if (!*line) continue;
				if (auto status = emit(pid, start, **line); !status) return status;
				++count;
			}

			auto stats = (*events)->backlog();
			events->reset();
			Record out;
			out.number("game_pid", pid);
			out.number("duration_ms", duration_cast<milliseconds>(Poll::Clock::now() - start).count());
			out.number("records", count);
			auto* queue = yyjson_mut_obj_add_obj(out.doc, out.root, "queue");
			yyjson_mut_obj_add_uint(out.doc, queue, "items", stats.items);
			yyjson_mut_obj_add_uint(out.doc, queue, "bytes", stats.bytes);
			yyjson_mut_obj_add_uint(out.doc, queue, "peak_items", stats.peak_items);
			yyjson_mut_obj_add_uint(out.doc, queue, "peak_bytes", stats.peak_bytes);
			yyjson_mut_obj_add_uint(out.doc, queue, "dropped_items", stats.dropped_items);
			yyjson_mut_obj_add_uint(out.doc, queue, "dropped_bytes", stats.dropped_bytes);
			if (!result) out.field("stopped", result.error().operation.data());
			if (auto status = out.print("summary", "game.events"); !status) return status;
			return result;
		}
	} // namespace

	export struct EventCommands
	{
		Branch group;
		args::Command watch{group, "watch", "Stream game debug records as NDJSON."};
		Option seconds{watch, "seconds", "Duration (0.001 to 300 seconds)", {"seconds"}, "30", Options::Single};
		Option limit{watch, "limit", "Maximum records (1 to 10000)", {"limit"}, "1000", Options::Single};
		Option pid{watch, "pid", "Select one game process", {"pid"}, Options::Single};

		explicit EventCommands(args::Command& parent) : group(parent, "events", "Observe Warframe debug events.") {}

		int execute()
		{
			if (!watch) return usage("expected watch");
			double time{};
			unsigned count{};
			int selected{};
			if (pid && (!number(*pid, selected) || selected <= 0)) return usage("expected a positive game PID");
			if (!number(*seconds, time) || !std::isfinite(time) || time < .001 || time > 300)
				return usage("duration must be between 0.001 and 300 seconds");
			if (!number(*limit, count) || !count || count > 10000) return usage("limit must be between 1 and 10000");
			auto duration = std::chrono::round<std::chrono::milliseconds>(std::chrono::duration<double>(time));
			session::StopSignals stop;
			if (auto status = stop.listen(); !status) return finish(status);
			auto result = watch_events(duration, count, pid ? std::optional{selected} : std::nullopt, stop.fd());
			auto code = stop.exit_status();
			if (!code) return finish(std::unexpected(code.error()));
			return *code ? **code : finish(result);
		}
	};
} // namespace retinue::inspect
