module;

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.poe2.snapshot;
import retinue.tools.output;
import retinue.inspect.memory.capture;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.poe2.output;
import retinue.inspect.poe2.manifest;
import retinue.poe2.process;
import retinue.poe2.state;

namespace retinue::inspect
{
	namespace
	{
		void describe(Record& out, PoeSource const& source, poe2::Layout const& layout)
		{
			auto doc = out.doc;
			auto p = yyjson_mut_obj_add_obj(doc, out.root, "process");
			yyjson_mut_obj_add_uint(doc, p, "pid", source.process.pid);
			yyjson_mut_obj_add_uint(doc, p, "started", source.process.started);
			yyjson_mut_obj_add_str(doc, p, "executable", source.path.c_str());
			yyjson_mut_obj_add_uint(doc, p, "image_base", source.base);
			put_layout(doc, yyjson_mut_obj_add_obj(doc, out.root, "layout"), layout);
		}

		Status sample(session::Observation& memory, PoeSource const& source, poe2::Layout const& layout,
			std::string const& path, bool record)
		{
			using namespace std::chrono;
			auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
			auto result = poe2::state::observe(memory, source.base, layout);
			auto elapsed = memory.elapsed();
			if (!memory.current()) return fail(Errc::invalid, "PoE2 session changed before publication");

			Record out;
			describe(out, source, layout);
			if (record)
			{
				out.number("schema", 1);
				files::JsonText json(yyjson_mut_val_write(out.root, 0, nullptr), std::free);
				if (!json || std::strlen(json.get()) > 65536) return fail(Errc::invalid, "oversized PoE2 manifest");
				auto ok = capture::save(path, memory, source.process.pid, now, "poe2.json", json.get());
				if (!ok) return ok;
				yyjson_mut_obj_remove_key(out.root, "schema");
			}
			auto d = out.doc;
			auto data = yyjson_mut_obj_add_obj(d, out.root, "snapshot");
			auto record_body = json::Object(out, data);
			if (result) tools::write(record_body.object("Ok"), *result);
			else record_body.text("Err", result.error().operation);
			auto usage = yyjson_mut_obj_add_obj(d, out.root, "usage");
			yyjson_mut_obj_add_uint(d, usage, "elapsed_ms", elapsed.count());
			yyjson_mut_obj_add_uint(d, usage, "timeout_ms", memory.limits().duration.count());
			yyjson_mut_obj_add_uint(d, usage, "read_bytes_reserved", memory.used());
			yyjson_mut_obj_add_uint(d, usage, "write_bytes_reserved", 0);
			yyjson_mut_obj_add_uint(d, usage, "max_read_bytes", memory.limits().bytes);
			yyjson_mut_obj_add_uint(d, usage, "max_write_bytes", 0);
			if (path.empty()) yyjson_mut_obj_add_null(d, out.root, "capture");
			else out.field("capture", path.c_str());
			if (auto ok = out.print(); !ok) return ok;
			if (!result) return std::unexpected(result.error());
			return {};
		}

		Result<poe2::Layout> live_layout(session::Loaded const& game)
		{
			auto file = session::read_executable(game);
			if (!file) return std::unexpected(file.error());
			return poe_layout(*file);
		}
	} // namespace

	export Status poe_snapshot(std::optional<pid_t> pid, std::string const& output)
	{
		auto running = session::discover(poe2::policy(), pid);
		if (!running) return std::unexpected(running.error());
		if (!running->game) return fail(Errc::invalid, "PoE2 is not running");
		auto& game = *running->game;
		auto layout = live_layout(game);
		if (!layout) return std::unexpected(layout.error());
		auto memory = session::Observation::live(game, poe2::state::limits(!output.empty()));
		if (!memory) return std::unexpected(memory.error());
		return sample(*memory, {game.process, game.path, game.base}, *layout, output, !output.empty());
	}

	export Status poe_replay(std::string const& path)
	{
		auto info = poe_manifest(path);
		if (!info) return std::unexpected(info.error());
		auto replay = capture::load(path, poe2::state::limits(false));
		if (!replay) return std::unexpected(replay.error());
		if (replay->pid != info->source.process.pid) return fail(Errc::invalid, "capture process identity mismatch");
		return sample(replay->memory, info->source, info->layout, path, false);
	}
} // namespace retinue::inspect
