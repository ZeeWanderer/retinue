module;

#include <expected>
#include <optional>
#include <string>
#include <sys/types.h>
#include <yyjson.h>

export module retinue.inspect.process;
import retinue.inspect.output;
import retinue.inspect.cache.reader;
import retinue.inspect.scripts.decompiler;
import retinue.warframe.builds;
import retinue.warframe.process;
import retinue.warframe.reports;
import retinue.poe2.process;

namespace retinue::inspect
{
	export void executable_identity(
		Record& out, yyjson_mut_val* id, session::Loaded const& image, session::FileIdentity const& info)
	{
		yyjson_mut_obj_add_uint(out.doc, id, "pid", image.process.pid);
		warframe::reports::describe_executable(out, yyjson_mut_obj_add_obj(out.doc, id, "executable"), image, info);
	}

	namespace
	{
		void game_status(Record& out, yyjson_mut_val* game)
		{
			auto state = session::discover(warframe::policy());
			auto error = [&](Error e)
			{
				yyjson_mut_obj_add_str(out.doc, game, "status", "error");
				yyjson_mut_obj_add_str(out.doc, game, "error", e.operation.data());
			};
			if (!state) return error(state.error());
			auto* adapter = yyjson_mut_obj(out.doc);
			if (!state->game)
			{
				yyjson_mut_obj_add_str(out.doc, game, "status", "stopped");
				yyjson_mut_obj_add_null(out.doc, game, "identity");
				yyjson_mut_obj_add_str(out.doc, adapter, "status", "unsupported");
				yyjson_mut_obj_add_str(out.doc, adapter, "reason", "capture has no executable identity");
			}
			else
			{
				auto file = session::fingerprint(*state->game);
				if (!file) return error(file.error());
				yyjson_mut_obj_add_str(out.doc, game, "status", "running");
				executable_identity(out, yyjson_mut_obj_add_obj(out.doc, game, "identity"), *state->game, *file);
				if (auto* build = warframe::resolve(file->sha256))
				{
					yyjson_mut_obj_add_str(out.doc, adapter, "status", "supported");
					yyjson_mut_obj_add_strn(out.doc, adapter, "id", build->id.data(), build->id.size());
					auto* caps = yyjson_mut_obj_add_arr(out.doc, adapter, "capabilities");
					yyjson_mut_arr_add_str(out.doc, caps, "scaleform_ui_v1");
				}
				else
				{
					yyjson_mut_obj_add_str(out.doc, adapter, "status", "not_probed");
				}
			}
			yyjson_mut_obj_add_val(out.doc, game, "adapter", adapter);
		}
	} // namespace

	export Status doctor()
	{
		Record out;
		auto* doc = out.doc;
		auto* version = yyjson_mut_obj_add_obj(doc, out.root, "retinue-inspect");
		yyjson_mut_obj_add_str(doc, version, "version", RETINUE_VERSION);
		game_status(out, yyjson_mut_obj_add_obj(doc, out.root, "game"));
		auto* tools = yyjson_mut_obj_add_obj(doc, out.root, "tools");
		auto* tool = yyjson_mut_obj_add_obj(doc, tools, "luau_decompiler");
		auto info = decompiler_status();
		yyjson_mut_obj_add_bool(doc, tool, "available", info.available);
		yyjson_mut_obj_add_bool(doc, tool, "compatible", info.error.empty());
		auto field = [&](char const* key, std::optional<std::string> const& value)
		{
			if (value) yyjson_mut_obj_add_strn(doc, tool, key, value->data(), value->size());
			else yyjson_mut_obj_add_null(doc, tool, key);
		};
		field("path", info.path);
		field("version", info.version);
		if (info.protocol) yyjson_mut_obj_add_uint(doc, tool, "protocol", *info.protocol);
		else yyjson_mut_obj_add_null(doc, tool, "protocol");
		if (info.error.empty()) yyjson_mut_obj_add_null(doc, tool, "error");
		else yyjson_mut_obj_add_strn(doc, tool, "error", info.error.data(), info.error.size());
		auto decoder = decoder_status(doc, yyjson_mut_obj_add_obj(doc, tools, "oodle_decoder"));
		if (!decoder) return decoder;
		return out.print();
	}

	export Status process(bool poe, std::optional<pid_t> pid)
	{
		auto policy = poe ? poe2::policy() : warframe::policy();
		auto state = session::discover(policy, pid);
		if (!state) return std::unexpected(state.error());
		Record out;
		if (!poe)
		{
			auto* game = yyjson_mut_obj_add_obj(out.doc, out.root, "game");
			yyjson_mut_obj_add_bool(out.doc, game, "running", state->game.has_value());
			yyjson_mut_obj_add_bool(out.doc, game, "launcher_running", state->launcher.has_value());
			yyjson_mut_obj_add_str(out.doc, game, "phase",
				state->game     ? "game" :
				state->launcher ? "launcher" :
								  "stopped");
			if (state->game) yyjson_mut_obj_add_uint(out.doc, game, "pid", state->game->process.pid);
			else if (state->launcher) yyjson_mut_obj_add_uint(out.doc, game, "pid", state->launcher->pid);
			if (state->proton.compat_data)
				yyjson_mut_obj_add_str(out.doc, game, "compat_data", state->proton.compat_data->c_str());
		}
		if (!state->game)
		{
			if (poe) out.root = yyjson_mut_null(out.doc);
			else out.put("identity", yyjson_mut_null(out.doc));
			return out.print();
		}
		auto const& image = state->game;
		if (poe)
		{
			out.number("pid", image->process.pid);
			out.number("started", image->process.started);
			out.field("executable", image->path.c_str());
			out.number("image_base", image->base);
		}
		else
		{
			auto info = session::fingerprint(*image);
			if (!info) return std::unexpected(info.error());
			executable_identity(out, yyjson_mut_obj_add_obj(out.doc, out.root, "identity"), *image, *info);
		}
		return out.print();
	}
} // namespace retinue::inspect
