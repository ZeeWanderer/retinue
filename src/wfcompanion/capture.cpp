module;

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

module retinue.wf.commands;
import retinue.wf.image_p;
import retinue.window_capture;
import retinue.warframe.reports;
import retinue.warframe.recording;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono;
		using namespace std::chrono_literals;
		namespace fs = std::filesystem;

		std::uint64_t millis(auto elapsed)
		{
			return duration_cast<milliseconds>(elapsed).count();
		}

		struct PNG
		{
			paint::Extent size;
			std::vector<std::uint8_t> pixels;
			std::string_view bytes() const
			{
				return {reinterpret_cast<char const*>(pixels.data()), pixels.size()};
			}
		};

		Result<PNG> capture(std::stop_token stop, bool allow_fixture)
		{
			auto encode = [&](auto const& image, paint::Extent size) -> Result<PNG>
			{
				if (stop.stop_requested()) return fail(Errc::cancelled, "reward capture cancelled");
				auto encoded = paint::png(image);
				if (!encoded) return std::unexpected(encoded.error());
				return PNG{size, std::move(*encoded)};
			};
			if (auto path = std::getenv("WFCOMPANION_RELIC_SCREENSHOT"); allow_fixture && path)
			{
				auto image = saved_image(path);
				if (!image) return std::unexpected(image.error());
				return encode(*image, {image->width(), image->height()});
			}
			auto image = session::capture_window(application, game_class, stop);
			if (!image) return std::unexpected(image.error());
			return encode(*image, image->size());
		}

		struct Recorder
		{
			CaptureRequest const& request;
			Signals::Trigger const& opening;
			session::Loaded const& game;
			std::uint64_t generation;
			Profile const* profile;
			std::stop_token stop;
			Time deadline = opening.observed + capture_timeout;
			CaptureResult result{};
			bool ui_written{};
			json::Document metadata{};
			json::Object root{metadata, metadata.root};

			Status check() const
			{
				if (stop.stop_requested()) return fail(Errc::cancelled, "reward capture cancelled");
				if (Clock::now() >= deadline) return fail(Errc::io, "reward capture timed out");
				if (session::identify(game.process.pid) != game.process)
					return fail(Errc::cancelled, "game changed during reward capture");
				return {};
			}

			Status image(session::Recording& dir, json::Object out)
			{
				auto shot = capture(stop, true);
				if (!shot) return std::unexpected(shot.error());
				if (auto ok = check(); !ok) return ok;
				auto captured = Clock::now();
				root.number("image_captured_at_unix_ms", now_ms());
				root.number("armed_to_capture_ms", millis(captured - request.start));
				root.number("trigger_to_capture_ms", millis(captured - opening.observed));
				if (auto ok = dir.write("relic-reward.png", shot->bytes()); !ok) return ok;
				out.text("path", (fs::path(request.directory) / "relic-reward.png").native());
				out.number("width", shot->size.width);
				out.number("height", shot->size.height);
				return {};
			}

			Status ui(session::Recording& dir, json::Object out)
			{
				if (auto ok = check(); !ok) return ok;
				if (!profile) return fail(Errc::invalid, "no verified game profile");
				auto& binding = profile->fields.display;
				if (!binding) return std::unexpected(binding.error());
				auto memory = session::Observation::live(
					game, {duration_cast<milliseconds>(deadline - Clock::now()), 128ull << 20, 0, stop});
				if (!memory) return std::unexpected(memory.error());
				json::Document doc;
				json::Object report{doc, doc.root};
				report.number("schema", 5);
				report.number("captured_at_unix_ms", now_ms());
				auto identity = report.object("identity");
				identity.number("pid", game.process.pid);
				warframe::reports::describe_executable(doc, identity.object("executable").node, game, profile->file);
				warframe::recording::display(doc.doc, report.object("scaleform").node, *binding);
				warframe::ui::Reader reader{*memory, game.base, *binding};
				auto data = warframe::recording::observe(*memory, reader, report.object("scan"));
				result.read = memory->used();
				if (!data) return std::unexpected(data.error());
				auto labels = reader.rewards(data->data.movies);
				result.read = memory->used();
				if (auto ok = warframe::recording::finish(report, game.process.pid, *memory, *data); !ok) return ok;
				auto json = doc.encode();
				if (!json) return std::unexpected(json.error());
				if (auto ok = check(); !ok) return ok;
				if (auto ok = dir.bundle(*memory, "scaleform-memory.bin", "ui.json", *json); !ok) return ok;
				ui_written = true;
				auto summary = out.object("summary");
				summary.number("movies", data->data.movies.size());
				summary.number("bytes", memory->recorded().data.size());
				summary.number("blocks", memory->recorded().blocks.size());
				summary.flag("truncated", memory->recorded().truncated);
				if (memory->recorded().truncated) return fail(Errc::invalid, "incomplete UI recording");
				if (!labels) return std::unexpected(labels.error());
				summary.number("reward_slots", labels->names.size());
				return {};
			}

			Status run()
			{
				if (auto ok = check(); !ok) return ok;
				fs::path path(request.directory);
				std::error_code ec;
				fs::create_directories(path.parent_path(), ec);
				if (ec) return fail(Errc::io, "prepare capture directory", unsigned(ec.value()));
				auto dir = session::Recording::create(path);
				if (!dir) return std::unexpected(dir.error());
				root.number("schema", 2);
				root.text("kind", "relic_reward");
				root.text("trigger", "debug_output");
				root.text("job", request.job);
				root.number("game_pid", game.process.pid);
				root.number("session_generation", generation);
				root.number("armed_at_unix_ms", request.timestamp);
				root.number("observed_at_unix_ms", millis(opening.timestamp.time_since_epoch()));
				auto attempt = [&](char const* key, auto operation)
				{
					auto part = root.object(key);
					auto ok = (this->*operation)(*dir, part);
					part.text("status", ok ? "captured" : ui_written ? "partial" : "failed");
					if (!ok) part.text("error", ok.error().operation);
					return ok;
				};
				auto window = attempt("image", &Recorder::image);
				auto screen = attempt("ui_capture", &Recorder::ui);
				root.number("saved_at_unix_ms", now_ms());
				auto budget = root.object("budget");
				budget.number("elapsed_ms", millis(Clock::now() - opening.observed));
				budget.number("read_bytes_reserved", result.read);
				budget.number("write_bytes_reserved", dir->written());
				budget.number("timeout_ms", capture_timeout.count());
				auto index = metadata.encode();
				if (!index) return std::unexpected(index.error());
				if (auto ok = dir->write("metadata.json", *index); !ok) return ok;
				result.written = dir->written();
				if (auto ok = check(); !ok) return ok;
				if (!window && !screen && !ui_written) return screen;
				if (!window || !screen)
				{
					result.state = "partial";
					result.error = !window ? window.error() : screen.error();
				}
				else result.state = "saved";
				return {};
			}
		};
	} // namespace

	CaptureResult record(CaptureRequest const& request, Signals::Trigger const& opening, session::Loaded const& game,
		std::uint64_t generation, Profile const* profile, std::stop_token stop)
	{
		Recorder job{request, opening, game, generation, profile, stop};
		if (auto ok = job.run(); !ok)
		{
			job.result.state = ok.error().code == Errc::cancelled ? "cancelled" : "failed";
			job.result.error = ok.error();
		}
		job.result.elapsed = millis(Clock::now() - opening.observed);
		return job.result;
	}

	Result<std::string> screenshot(char const* path)
	{
		auto image = capture({}, false);
		if (!image) return std::unexpected(image.error());
		session::Fd file(::open(path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_CREAT | O_TRUNC | O_NONBLOCK, 0600));
		if (file.get() < 0) return fail(Errc::io, "open screenshot", errno);
		auto bytes = image->bytes();
		while (!bytes.empty())
		{
			auto n = ::write(file.get(), bytes.data(), bytes.size());
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "write screenshot", n < 0 ? errno : 0);
			bytes.remove_prefix(n);
		}
		auto [w, h] = image->size;
		return std::string("saved ") + path + " (" + std::to_string(w) + "x" + std::to_string(h) + ")";
	}
} // namespace retinue::wf
