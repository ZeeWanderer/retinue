#include <algorithm>
#include <args.hxx>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import retinue.tools;
import retinue.launch;
import retinue.inspect.archive;
import retinue.inspect.commands;
import retinue.inspect.combat.commands;
import retinue.inspect.cache.commands;
import retinue.completion;
import retinue.inspect.compatibility;
import retinue.inspect.daemon;
import retinue.inspect.warframe.events;
import retinue.inspect.warframe.gep;
import retinue.inspect.process;
import retinue.inspect.poe2.output;
import retinue.inspect.poe2.snapshot;
import retinue.inspect.memory.commands;
import retinue.inspect.ui.commands;
import retinue.inspect.warframe.player;
import retinue.inspect.warframe.weapon;
import retinue.inspect.scripts.commands;
import retinue.inspect.warframe.output;
import retinue.warframe.builds;

namespace retinue::inspect
{
	namespace
	{

		struct Requests
		{
			Branch group;
			Option game{group, "game", "warframe, poe2 or arc", {"game"}, "warframe", Options::Single};
			args::Command status{group, "status", "Report service generation and workload."};
			args::Command get{group, "get", "Fetch a dataset."};
			String dataset{
				get, "dataset", "Session, open incidents, incident-history or Warframe dataset", Options::Required};
			args::Command subscribe{group, "subscribe", "Stream updates as NDJSON."};
			String stream{subscribe, "feed",
				"Warframe: player, notifications, foundry, calendar or fissures. PoE2: session or events.",
				Options::Required};
			Option view{
				subscribe, "view", "Warframe player: metadata (default), hud or full", {"view"}, Options::Single};
			Option seconds{subscribe, "seconds", "Duration (0.001 to 300 seconds)", {"seconds"}, "30", Options::Single};
			Option limit{subscribe, "limit", "Maximum records including initial (1 to 1000)", {"limit"}, "1000",
				Options::Single};

			explicit Requests(args::ArgumentParser& root) : group(root, "daemon", "Inspect a local daemon session.")
			{
				for (auto* command : {&get, &subscribe}) command->Add(game);
			}

			int execute()
			{
				Daemon options;
				auto selected = tools::game(*game);
				if (!selected) return usage("unknown daemon game");
				options.game = *selected;
				if (status) options.action = "status";
				else if (get)
				{
					options.action = "get";
					options.dataset = *dataset;
				}
				else if (subscribe)
				{
					options.action = "subscribe";
					options.dataset = *stream;
					if (view)
					{
						if (options.game != service::Game::warframe || options.dataset != "player")
							return usage("--view requires the Warframe player feed");
						using View = service::WatchPlayer::View;
						if (*view == "hud") options.view = View::hud;
						else if (*view == "full") options.view = View::full;
						else if (*view != "metadata") return usage("expected metadata, hud or full");
					}
					double duration{};
					if (!number(*seconds, duration) || !std::isfinite(duration) || duration < .001 || duration > 300)
						return usage("duration must be between 0.001 and 300 seconds");
					options.duration =
						std::chrono::round<std::chrono::milliseconds>(std::chrono::duration<double>(duration));
					if (!number(*limit, options.limit) || !options.limit || options.limit > 1000)
						return usage("limit must be between 1 and 1000");
				}
				else return usage("expected status, get or subscribe");
				if (!status && options.dataset.empty()) return usage("missing dataset");
				return finish(run(options));
			}
		};

		struct Reports
		{
			Branch group;
			Option sha{group, "sha256", "Expected executable identity", {"sha256", "adapter"}, Options::Single};
			args::Command verify{group, "verify", "Check report schema and executable identity."};
			String verify_file{verify, "file", "Report file", Options::Required};
			args::Command list{group, "list", "List query inputs."};
			String list_file{list, "file", "Report file", Options::Required};
			args::Command get{group, "get", "Return one query with results."};
			String get_file{get, "file", "Report file", Options::Required};
			String index{get, "index", "Zero-based query index", Options::Required};

			explicit Reports(args::Command& parent) : group(parent, "report", "Read exported Ghidra reports.")
			{
				for (auto* command : {&verify, &get, &list}) command->Add(sha);
			}

			int execute(bool warframe)
			{
				Archive report{};
				if (get)
				{
					report.action = Archive::Action::get;
					report.file = *get_file;
					if (!number(*index, report.index)) return usage("invalid report index");
				}
				else if (list)
				{
					report.action = Archive::Action::list;
					report.file = *list_file;
				}
				else if (verify)
				{
					report.action = Archive::Action::verify;
					report.file = *verify_file;
				}
				else return usage("expected verify, list or get");
				if (sha) report.expected = *sha;
				if (warframe)
				{
					report.adapter = [](std::string_view full) -> std::optional<std::string_view>
					{
						if (auto* build = warframe::resolve(full)) return build->id;
						return {};
					};
					if (sha)
					{
						if (auto* build = warframe::resolve(*sha)) report.expected = build->sha256;
					}
				}
				return finish(run(report));
			}
		};
	} // namespace
} // namespace retinue::inspect

int main(int argc, char** argv)
{
	using namespace retinue::inspect;
	(void)retinue::session::installed_executable();
	std::signal(SIGPIPE, SIG_IGN);
	Commands cli("Read-only Retinue diagnostics.");
	cli.Prog("retinue-inspect");
	args::HelpFlag help(cli, "help", "Show usage", {'h', "help"}, Options::Global);
	args::Flag version(cli, "version", "Print version", {'V', "version"}, Options::Global);
	args::CompletionFlag suggest(cli, {"complete"});
	Requests daemon(cli);
	Branch native(cli, "native", "Inspect game-independent reports.");
	Reports portable(native);
	Branch warframe(cli, "warframe", "Inspect Warframe data.");
	args::Command doctor_alias(cli, "doctor", "Alias for warframe doctor.");
	args::Command wf_doctor(warframe, "doctor", "Check game identity and external tools.");
	Reports recorded(warframe);
	Resources resources(warframe);
	Scripts scripts(warframe);
	EventCommands events(warframe);
	GepCommands gep(warframe);
	MemoryCommands memory(warframe, true);
	UiCommands ui(warframe);
	EquipmentCommand equipment(warframe);
	CombatCommands combat(warframe);
	MemoryCommands explicit_memory(cli, false);
	Branch poe2(cli, "poe2", "Inspect Path of Exile 2.");
	args::Command adapter(poe2, "adapter", "Resolve bindings from the installed Path of Exile 2 executable.");
	args::Command wf_adapter_cmd(
		warframe, "adapter", "Probe the running game, inspect a file or list recorded layouts.");
	args::Command metadata(warframe, "metadata", "Read the game's Archimedea equipment pools.");
	args::Command inventory(warframe, "inventory", "Read synchronized stacks, recipes and foundry jobs.");
	args::Flag list(wf_adapter_cmd, "list", "List recorded layouts", {"list"}, Options::Single);
	args::Command check(cli, "compatibility", "Check installed game files without starting the game.");
	String game(check, "game", "warframe or poe2", Options::Required);
	Option exe(check, "path", "Inspect a specific executable without caching", {"exe"}, Options::Single);
	Option hint(check, "path", "Installation hint from game metadata", {"hint"}, Options::Single);
	adapter.Add(exe);
	wf_adapter_cmd.Add(exe);
	args::Command wf_process(warframe, "process", "Show the running Warframe process and executable identity.");
	args::Command poe_process(poe2, "process", "Show the running Path of Exile 2 process and loaded image.");
	Option pid(wf_process, "pid", "Select one game process", {"pid"}, Options::Single);
	wf_adapter_cmd.Add(pid);
	inventory.Add(pid);
	metadata.Add(pid);
	Option metadata_path(metadata, "path", "Save equipment metadata as JSON", {"output"}, Options::Single);
	poe_process.Add(pid);
	args::Command snapshot(poe2, "snapshot", "Observe a running Path of Exile 2 session.");
	snapshot.Add(pid);
	Option output(snapshot, "path", "Record observed ranges in a new directory", {"output"}, Options::Single);
	args::Command replay(poe2, "replay", "Read a recorded Path of Exile 2 session.");
	String directory(replay, "directory", "Capture directory", Options::Required);
	args::Command completion(cli, "completion", "Generate shell completion.");
	String shell(completion, "shell", "bash, fish, zsh, powershell or elvish", Options::Required);

	std::vector<std::string> words(argv + 1, argv + argc);
	if (!words.empty() && words.front() == "game") words.front() = "warframe";
	if (!words.empty() && words.back() == "help" && !std::ranges::contains(words, "--")) words.back() = "--help";
	cli.ParseArgs(words);
	if (cli.GetError() == args::Error::Completion)
	{
		for (auto& word : suggest.reply) std::puts(word.c_str());
		return 0;
	}
	if (version)
	{
		std::puts("retinue-inspect " RETINUE_VERSION);
		return 0;
	}
	if (words.empty() || help)
	{
		cli.print_help();
		return words.empty() ? 2 : 0;
	}
	if (cli.GetError() != args::Error::None) return usage(cli.GetErrorMsg());
	if (daemon.group) return daemon.execute();
	if (portable.group) return portable.execute(false);
	if (recorded.group) return recorded.execute(true);
	if (resources.group) return resources.execute();
	if (scripts.group) return scripts.execute();
	if (events.group) return events.execute();
	if (gep.group) return gep.execute();
	if (memory.group) return memory.execute();
	if (ui.group) return ui.execute();
	if (equipment.command) return equipment.execute();
	if (combat.group) return combat.execute();
	if (explicit_memory.group) return explicit_memory.execute();
	if (inventory || metadata || (wf_adapter_cmd && !list && !exe))
	{
		int selected{};
		if (pid && (!number(*pid, selected) || selected <= 0)) return usage("expected a positive Warframe PID");
		if (metadata_path && metadata_path->empty()) return usage("expected an output file");
		auto mode = inventory ? PlayerReport::inventory : metadata ? PlayerReport::metadata : PlayerReport::adapter;
		return finish(player_report(mode, pid ? std::optional{selected} : std::nullopt, *metadata_path));
	}
	if (check || adapter || wf_adapter_cmd)
	{
		if ((exe && (*exe).empty()) || (hint && (*hint).empty())) return usage("expected a nonempty path");
		if (adapter) return finish(poe_adapter(*exe));
		if (wf_adapter_cmd)
		{
			if (pid || (list && exe)) return usage("--list, --exe and --pid are mutually exclusive");
			return finish(list ? wf_adapters() : wf_adapter(*exe));
		}
		if (*game != "poe2" && *game != "warframe") return usage("expected warframe or poe2");
		if (exe && hint) return usage("--exe and --hint are mutually exclusive");
		return finish(compatibility(*game == "warframe", *exe, *hint));
	}
	if (wf_doctor || doctor_alias) return finish(doctor());
	if (replay)
	{
		if (directory->empty()) return usage("expected a nonempty capture path");
		return finish(poe_replay(*directory));
	}
	if (wf_process || poe_process || snapshot)
	{
		int selected = 0;
		if (pid && (!number(*pid, selected) || selected <= 0)) return usage("expected a positive game PID");
		if (snapshot)
		{
			if (output && output->empty()) return usage("expected a nonempty capture path");
			return finish(poe_snapshot(pid ? std::optional{selected} : std::nullopt, *output));
		}
		return finish(process(bool(poe_process), pid ? std::optional{selected} : std::nullopt));
	}
	if (completion) return retinue::arguments::completion_script(*shell, argv[0]);
	return usage("missing command");
}
