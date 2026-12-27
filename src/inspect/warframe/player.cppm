module;

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.warframe.player;
import retinue.warframe.player;
import retinue.warframe.reports;
import retinue.warframe.process;
import retinue.inspect.files;
import retinue.inspect.ui.output;
import retinue.inspect.warframe.output;
import retinue.inspect.process;

namespace retinue::inspect
{
	export enum class PlayerReport
	{
		adapter,
		metadata,
		inventory
	};
	namespace
	{
		using namespace warframe::player;
		using namespace std::chrono_literals;

		using warframe::reports::inventory_report;
		using warframe::reports::pools;

		Status write_metadata(Record& record, std::filesystem::path const& path)
		{
			files::JsonText json(yyjson_mut_val_write(record.root, YYJSON_WRITE_PRETTY, nullptr), std::free);
			if (!json) return fail(Errc::decode, "serialize equipment metadata");
			std::error_code ec;
			if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
			if (ec) return fail(Errc::io, "create metadata directory", ec.value());
			session::Fd file(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600));
			if (file.get() < 0) return fail(Errc::io, "open metadata report", errno);
			if (auto ok = files::output(json.get(), file.get()); !ok) return ok;
			return files::output("\n", file.get());
		}

		template <class T, class Layout, class Fn>
		Result<T> observe(session::Loaded const& game, Result<Layout> const& layout, session::Limits limits, Fn decode)
		{
			if (!layout) return std::unexpected(layout.error());
			auto memory = Observation::live(game, limits);
			if (!memory) return std::unexpected(memory.error());
			auto data = decode(*memory, game.base, *layout);
			if (!memory->current()) return fail(Errc::invalid, "Warframe session changed");
			return data;
		}
	} // namespace

	export Status player_report(PlayerReport which, std::optional<pid_t> pid, std::string const& output)
	{
		auto state = session::discover(warframe::policy(), pid);
		if (!state) return std::unexpected(state.error());
		if (!state->game) return fail(Errc::invalid, "Warframe is not running");
		auto& game = *state->game;
		auto file = session::read_executable(game);
		if (!file) return std::unexpected(file.error());
		auto layout = wf_layout(*file);
		if (!layout) return std::unexpected(layout.error());
		std::string{}.swap(file->bytes);
		Record record;
		Fields out{record, record.root};
		auto items = [&]() -> Result<Inventory>
		{
			auto data = observe<std::optional<Inventory>>(game, layout->inventory, {5s, 128ull << 20, 0}, inventory);
			if (!data) return std::unexpected(data.error());
			if (!*data) return fail(Errc::invalid, "inventory profile unavailable");
			return std::move(**data);
		};
		auto catalog = [&]
		{
			return observe<Pools>(game, layout->equipment, {60s, 64ull << 30, 0}, metadata);
		};
		if (which == PlayerReport::inventory)
		{
			auto data = items();
			if (!data) return std::unexpected(data.error());
			inventory_report(out, *data, false);
		}
		else if (which == PlayerReport::metadata)
		{
			auto data = catalog();
			if (!data) return std::unexpected(data.error());
			pools(out, game, file->identity, *data);
		}
		else
		{
			executable_identity(record, out.object("identity").node, game, file->identity);
			auto probes = out.object("probes");
			auto scan = observe<warframe::ui::Registry>(game, layout->display, {5s, 128ull << 20, 0},
				[](auto& memory, auto base, auto display)
				{ return warframe::ui::Reader{memory, base, display}.registry(); });
			auto adapter = out.object("adapter");
			auto screen = probes.object("scaleform");
			if (scan)
			{
				adapter.text("status", "supported");
				adapter.text("id", "validated_bindings");
				yyjson_mut_arr_add_str(out.doc(), adapter.array("capabilities"), "scaleform_ui_v1");
				screen.text("status", "available");
				screens::Output info{record, screen.object("scan").node};
				info.snapshot(game.process.pid, *scan);
				info.object("metrics").stats(*scan);
			}
			else
			{
				adapter.text("status", "unsupported");
				adapter.text("reason", scan.error().operation);
				screen.text("status", "unavailable");
				screen.text("stage", !layout->display              ? "adapter" :
									 scan.error().code == Errc::io ? "process_memory" :
																	 "flash_instances");
				screen.text("reason", scan.error().operation);
			}
			auto current = items();
			auto summary = probes.object("inventory");
			if (current)
			{
				summary.text("status", "available");
				inventory_report(summary, *current, true);
			}
			else
			{
				summary.text("status", "unavailable");
				summary.text("reason", current.error().operation);
			}
			probes.probe(
				"game_metadata", catalog(), [&](Fields n, Pools const& data) { pools(n, game, file->identity, data); });
		}
		auto current = session::identify(game.process.pid);
		if (!current || *current != game.process || !file->unchanged(game.path))
			return fail(Errc::invalid, "Warframe changed during observation");
		if (!output.empty()) return write_metadata(record, output);
		return record.print();
	}
} // namespace retinue::inspect
