module;

#include <algorithm>
#include <args.hxx>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <picosha2.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.warframe.gep;
import retinue.inspect.commands;
import retinue.inspect.files;
import retinue.inspect.process;
import retinue.inspect.memory.ranges;
import retinue.inspect.warframe.output;
import retinue.signals;
import retinue.warframe.player;
import retinue.warframe.responses;

namespace retinue::inspect
{
	namespace
	{
		using namespace std::chrono;
		using namespace warframe::responses;
		namespace fs = std::filesystem;
		constexpr auto stream = "game.gep";

		std::string hex_address(std::uint64_t address)
		{
			char text[18]{'0', 'x'};
			auto end = std::to_chars(text + 2, text + sizeof text, address, 16).ptr;
			return {text, end};
		}

		Status save(fs::path const& path, std::string const& bytes)
		{
			auto parent = path.parent_path();
			std::error_code ec;
			if (parent.has_parent_path()) fs::create_directories(parent.parent_path(), ec);
			if (ec) return fail(Errc::io, "create response parent", ec.value());
			if (::mkdir(parent.c_str(), 0700) && errno != EEXIST)
				return fail(Errc::io, "create response directory", errno);
			session::Fd dir(::open(parent.c_str(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
			if (dir.get() < 0) return fail(Errc::io, "open response directory", errno);
			auto name = path.filename();
			session::Fd out(::openat(dir.get(), name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
			if (out.get() >= 0)
			{
				auto ok = files::output(bytes, out.get());
				if (!ok) ::unlinkat(dir.get(), name.c_str(), 0);
				return ok;
			}
			if (errno != EEXIST) return fail(Errc::io, "create response evidence", errno);
			session::Fd input(::openat(dir.get(), name.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
			struct stat st{};
			if (input.get() < 0 || ::fstat(input.get(), &st) || !S_ISREG(st.st_mode) || (st.st_mode & 077) ||
				st.st_uid != ::geteuid() || st.st_size != off_t(bytes.size()) ||
				files::read(input.get(), bytes.size()) != bytes)
				return fail(Errc::invalid, "existing payload evidence is not private or differs");
			return {};
		}

		Status payload(Fields out, Payload const& p, fs::path const& directory, system_clock::time_point time)
		{
			auto hash = picosha2::hash256_hex_string(p.bytes->begin(), p.bytes->end());
			out.text("source", p.indirect ? "indirect" : "direct");
			out.number("observed_at_unix_ms", duration_cast<milliseconds>(time.time_since_epoch()).count());
			out.number("bytes", p.bytes->size());
			out.text("sha256", hash);
			out.flag("contains_inventory", p.inventory);
			if (!directory.empty())
			{
				auto path = directory / (hash + ".bin");
				if (auto ok = save(path, *p.bytes); !ok) return ok;
				out.text("file", path.string());
			}
			return {};
		}

		Status state(memory::Source& source, warframe::layout::Bindings const& fields, fs::path const& directory,
			Clock::duration elapsed)
		{
			auto base = source.game->base;
			auto& http = *fields.http;
			Record result;
			Fields root{result, result.root};
			executable_identity(result, root.object("identity").node, *source.game, *source.executable);
			root.number("discovery_ms", duration_cast<milliseconds>(elapsed).count());
			auto layout = root.object("layout");
			layout.text("manager_global", hex_address(base + http.manager));
			layout.text("queue_table_offset", hex_address(http.table));
			layout.text("item_base_offset", hex_address(http.item));
			layout.text("body_offset", hex_address(http.body));
			layout.probe("account", fields.account, put_account);
			auto start = Clock::now();
			auto account = root.object("account_seed");
			auto seed = fields.account ? warframe::player::account_seed(source.memory, base, *fields.account) :
			                             Result<std::optional<std::uint32_t>>{std::unexpected(fields.account.error())};
			account.text("status", seed && *seed ? "available" : "unavailable");
			if (seed && *seed) account.number("value", **seed);
			else account.text("reason", seed ? "account profile unavailable" : seed.error().operation);
			Reader reader(base, http);
			auto data = reader.poll(source.memory);
			auto time = system_clock::now();
			if (!source.memory.current()) return fail(Errc::invalid, "game exited during observation");
			root.number("read_ms", duration_cast<milliseconds>(Clock::now() - start).count());
			root.number("captured_at_unix_ms", duration_cast<milliseconds>(time.time_since_epoch()).count());
			auto list = root.array("payloads");
			if (!data)
			{
				root.text("response_error", data.error().operation);
			}
			else if (*data)
			{
				if (auto ok = payload(root.add(list), **data, directory, time); !ok) return ok;
			}
			return result.print();
		}

		void timing(Fields out, Timing const& stats)
		{
			out.number("count", stats.count);
			out.number("mean_us", stats.total_us / std::max<std::uint64_t>(stats.count, 1));
			out.number("max_us", stats.max_us);
		}

		Status watch(memory::Source const& source, warframe::layout::Http http, fs::path const& directory,
			milliseconds duration, unsigned limit, int stop)
		{
			auto feed = Feed::start(*source.game, http, Feed::Mode::changes);
			if (!feed) return std::unexpected(feed.error());
			auto& worker = **feed;
			session::Poll wait;
			auto ready = wait.add(worker.fd());
			auto cancelled = wait.add(stop);
			if (auto ok = wait.wait(); !ok) return ok;
			if (wait.readable(cancelled)) return {};
			auto started = worker.started();
			if (!started) return std::unexpected(started.error());
			if (!*started) return fail(Errc::io, "response sampler not ready");
			auto start = **started;
			auto end = start + duration;
			Record initial;
			executable_identity(initial, initial.root, *source.game, *source.executable);
			if (auto ok = initial.print("start", stream); !ok) return ok;
			unsigned count{};
			std::uint64_t sequence{};
			Timing delay, processing;
			Status status;
			while (count < limit && Clock::now() < end)
			{
				status = wait.wait(end);
				if (!status || wait.readable(cancelled) || !wait.readable(ready)) break;
				auto current = worker.next();
				if (!current)
				{
					status = std::unexpected(current.error());
					break;
				}
				if (!*current) continue;
				auto& sample = **current;
				auto received = Clock::now();
				delay.add(received - sample.captured);
				Record event;
				event.number("observed_after_ms", duration_cast<milliseconds>(sample.captured - start).count());
				if (auto ok = payload({event, event.root}, sample.payload, directory, sample.timestamp); !ok) return ok;
				if (auto ok = event.print("payload", stream); !ok) return ok;
				processing.add(Clock::now() - received);
				sequence = sample.sequence;
				++count;
			}
			worker.stop();
			auto metrics = worker.statistics();
			Record result;
			Fields out{result, result.root};
			executable_identity(result, out.object("identity").node, *source.game, *source.executable);
			out.number("duration_ms", duration_cast<milliseconds>(Clock::now() - start).count());
			out.number("poll_interval_ms", cadence.count());
			out.number("polls", metrics.work.count);
			out.number("max_poll_us", metrics.work.max_us);
			out.number("events", count);
			auto sampling = out.object("sampling");
			timing(sampling.object("poll"), metrics.work);
			timing(sampling.object("interval"), metrics.interval);
			timing(sampling.object("decode"), processing);
			timing(sampling.object("queue_delay"), delay);
			sampling.number("candidates", metrics.candidates);
			sampling.number("candidate_bytes", metrics.candidate_bytes);
			sampling.number("decoded_sequence", sequence);
			sampling.number("read_errors", metrics.read_errors);
			if (metrics.last_error) sampling.text("last_read_error", metrics.last_error->operation);
			auto queue = sampling.object("queue");
			queue.number("items", metrics.queue.items);
			queue.number("bytes", metrics.queue.bytes);
			queue.number("peak_items", metrics.queue.peak_items);
			queue.number("peak_bytes", metrics.queue.peak_bytes);
			queue.number("dropped_items", metrics.queue.dropped_items);
			queue.number("dropped_bytes", metrics.queue.dropped_bytes);
			if (!status) out.text("stopped", status.error().operation);
			if (auto ok = result.print("summary", stream); !ok) return ok;
			return status;
		}

		Status run(std::optional<pid_t> pid, fs::path const& directory, milliseconds duration, unsigned limit, int stop)
		{
			auto start = Clock::now();
			auto source = memory::open(pid, {}, {30s, 64u << 20, 0}, true);
			if (!source) return std::unexpected(source.error());
			auto layout = [&]() -> Result<warframe::layout::Bindings>
			{
				auto file = source->verified_file();
				if (!file) return std::unexpected(file.error());
				auto fields = wf_layout(*file);
				if (!file->unchanged(source->path))
					return fail(Errc::invalid, "executable changed during response discovery");
				return fields;
			}();
			if (!layout) return std::unexpected(layout.error());
			if (!layout->http) return std::unexpected(layout->http.error());
			if (duration.count()) return watch(*source, *layout->http, directory, duration, limit, stop);
			return state(*source, *layout, directory, Clock::now() - start);
		}
	} // namespace

	export struct GepCommands
	{
		Branch group;
		args::Command current{group, "state", "Inspect retained response metadata and account availability."};
		args::Command changes{group, "watch", "Stream changed responses as NDJSON."};
		Option pid{current, "pid", "Select one Warframe process", {"pid"}, Options::Single};
		Option directory{current, "directory", "Save private response evidence", {"payload-dir"}, Options::Single};
		Option seconds{changes, "seconds", "Duration (0.001 to 300 seconds)", {"seconds"}, "30", Options::Single};
		Option limit{changes, "count", "Maximum responses (1 to 1000)", {"limit"}, "1000", Options::Single};

		explicit GepCommands(args::Command& parent) : group(parent, "gep", "Observe Warframe inventory responses.")
		{
			changes.Add(pid);
			changes.Add(directory);
		}
		int execute()
		{
			if (!current && !changes) return usage("expected state or watch");
			pid_t selected{};
			if (pid && (!number(*pid, selected) || selected <= 0)) return usage("expected a positive PID");
			if (directory && directory->empty()) return usage("expected a payload directory");
			session::StopSignals stop;
			milliseconds duration{};
			unsigned count{};
			if (changes)
			{
				double time{};
				if (!number(*seconds, time) || !std::isfinite(time) || time < .001 || time > 300)
					return usage("duration must be between 0.001 and 300 seconds");
				if (!number(*limit, count) || !count || count > 1000) return usage("limit must be between 1 and 1000");
				duration = round<milliseconds>(std::chrono::duration<double>(time));
				if (auto ok = stop.listen(); !ok) return finish(ok);
			}
			auto status = run(pid ? std::optional{selected} : std::nullopt, *directory, duration, count, stop.fd());
			if (!changes) return finish(status);
			auto result = stop.exit_status();
			if (!result) return finish(std::unexpected(result.error()));
			return *result ? **result : finish(status);
		}
	};
} // namespace retinue::inspect
