#include <algorithm>
#include <args.hxx>
#include <charconv>
#include <filesystem>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <cstdlib>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

import retinue.arc.status;
import retinue.arguments;
import retinue.protocol.mutation;
import retinue.launch;
import retinue.completion;
import retinue.tools.output;
import retinue.tools.search;
import retinue.tools.builds;
import retinue.files;
import retinue.cli.doctor;
import retinue.cli.forma;
import retinue.cli.gui;
import retinue.cli.locations;
import retinue.cli.logs;
import retinue.cli.market;
import retinue.cli.mcp;
import retinue.cli.snapshots;
import retinue.cli.stats;
import retinue.cli.terminal;
import retinue.cli.watch;

namespace
{
	using namespace retinue;
	using namespace retinue::service;
	using retinue::cli::print;
	using namespace std::chrono_literals;

	int error(std::string_view message)
	{
		std::fprintf(stderr, "error: %.*s\n", int(message.size()), message.data());
		return 1;
	}

	int output(auto render)
	{
		json::Document doc;
		render(json::Object(doc, doc.root));
		auto encoded = doc.encode();
		if (!encoded) return error(encoded.error().operation);
		return std::puts(encoded->c_str()) < 0 || std::fflush(stdout) ? 1 : 0;
	}

	int describe_datasets(std::string_view selected, bool machine)
	{
		if (selected.empty())
		{
			if (machine) return output([](auto out) { tools::catalog(out, tools::Audience::player); });
			for (auto& table : query::datasets())
				std::puts(std::format("{:<16} {}", table.name, query::prerequisite(table.access)).c_str());
			return 0;
		}
		auto* table = query::dataset(selected);
		if (!table) return error("unknown dataset");
		if (machine) return output([&](auto out) { tools::write(out, *table); });
		std::puts(std::format("{} ({})", table->name, query::prerequisite(table->access)).c_str());
		for (auto& field : table->fields)
			std::puts(std::format("{:<16} {:<8}{}{}{}{}", field.name, query::name(field.type),
				field.nullable ? " optional" : "", field.search ? " searchable" : "", field.selected ? " default" : "",
				field.substring ? " :contains" : "")
					.c_str());
		return 0;
	}

	template <class T>
	int show(T const& value, bool machine)
	{
		if (machine) return output([&](auto out) { tools::write(out, value); });
		print(value);
		return std::fflush(stdout) != 0;
	}

	struct Client
	{
		std::string socket;
		bool machine;

		int refresh(std::vector<std::string> const& names, tools::SnapshotFiles const& files) const
		{
			using enum KnowledgeSource;
			std::vector<KnowledgeSource> plan;
			auto include = [&](KnowledgeSource id)
			{
				if (std::ranges::find(plan, id) == plan.end()) plan.push_back(id);
			};
			auto metadata = [&]
			{
				for (auto id : {nodes, languages, exports, wfcd, star_chart}) include(id);
			};
			if (names.empty() && !files.world && !files.trader) metadata();
			if (files.world) include(world);
			if (files.trader) include(trader);
			for (auto& name : names)
			{
				if (name == "all") metadata();
				else if (auto op = tools::refresh(name)) include(op->source);
				else return error("unknown refresh source: " + name);
			}
			if (std::ranges::find(plan, exports) != plan.end())
				for (auto id : {manifest, recipes, weapons, warframes, resources, upgrades}) std::erase(plan, id);
			if (std::ranges::find(plan, wfcd) != plan.end()) std::erase(plan, community);
			if (plan.size() == 1)
			{
				auto result = cli::refresh_source(socket, plan.front(), files);
				return result ? show(*result, machine) : error(result.error().operation);
			}

			// One provider failure must not cancel unrelated maintenance.
			std::vector<std::string> errors;
			bool success = true;
			for (auto id : plan)
			{
				auto reply = cli::refresh_source(socket, id, files);
				errors.emplace_back(reply ? "" : reply.error().operation);
				success &= reply.has_value();
				if (machine) continue;
				if (reply) print(*reply);
				else std::fprintf(stderr, "%s: %s\n", tools::source(id).name.data(), errors.back().c_str());
			}
			if (!machine) return !success;
			return output(
					   [&](auto out)
					   {
						   out.flag("success", success);
						   auto rows = out.array("results");
						   for (std::size_t i = 0; i < plan.size(); ++i)
						   {
							   auto row = out.add(rows);
							   row.text("source", tools::source(plan[i]).name);
							   row.flag("success", errors[i].empty());
							   if (!errors[i].empty()) row.text("error", errors[i]);
						   }
					   }) ||
			       !success;
		}

		template <class T>
		int read(tools::Request op) const
		{
			auto value = tools::read<T>(socket, std::move(op), tools::Clock::now() + 35s);
			if (!value) return error(value.error().operation);
			if constexpr (std::is_same_v<T, BuildStats>)
				if (!value->selection_error.empty()) return error(value->selection_error);
			return show(*value, machine);
		}

		template <class T>
		int document(std::string const& file, auto decode) const
		{
			auto input = file == "-" ? files::read(STDIN_FILENO, max_frame) : files::read(file, max_frame);
			if (!input) return error(input.error().operation);
			auto request = decode(*input);
			if (!request) return error(request.error().operation);
			return read<T>(std::move(*request));
		}

		int command(Command op) const
		{
			auto result = tools::read<CommandResult>(socket, std::move(op), tools::Clock::now() + 5s);
			if (!result) return error(result.error().operation);
			if (machine)
			{
				if (output(
						[&](auto out)
						{
							out.flag("applied", result->applied);
							out.text("detail", result->detail);
						}))
					return 1;
			}
			else if (!result->detail.empty()) std::puts(result->detail.c_str());
			return !result->applied;
		}

		int subscribe(tools::Feed feed, bool watch) const
		{
			tools::Subscription stream(socket, feed);
			for (;;)
			{
				auto item = stream.next(watch ? tools::Deadline::max() : tools::Clock::now() + 35s, watch);
				if (!item) return error(item.error().operation);
				if (!*item) return error("service deadline reached");
				int status = std::visit(
					[&]<class T>(T const& value)
					{
						if constexpr (std::is_same_v<T, FoundryView>)
						{
							if (machine) return output([&](auto out) { tools::write(out, value, stream.delta()); });
							print(value);
							return int(std::fflush(stdout) != 0);
						}
						else return show(value, machine);
					},
					**item);
				if (status || !watch) return status;
			}
		}
	};

	using namespace retinue::arguments;
	struct SnapshotOptions
	{
		args::Command& command;
		Option world{command, "file", "Use a separate world-state JSON file", {"world-file"}, Options::Single};
		Option trader{command, "file", "Use a separate trader inventory JSON file", {"trader-file"}, Options::Single};

		Result<tools::SnapshotFiles> files(unsigned ttl = 0)
		{
			if ((world && (*world).empty()) || (trader && (*trader).empty()))
				return fail(Errc::invalid, "empty snapshot path");
			return cli::snapshots(*world, *trader, ttl);
		}
	};

	struct CatalogOptions
	{
		args::Command& command;
		Option exports{command, "directory", "Read local PublicExport files for mods, items and codex", {"exports-dir"},
			Options::Single};
		Option knowledge{command, "directory", "Read local WFCDEnemy.json for enemies and drops", {"knowledge-dir"},
			Options::Single};

		Result<tools::CatalogRoots> roots()
		{
			tools::CatalogRoots roots;
			auto resolve = [](auto& option, std::string& out)
			{
				if (!option) return true;
				if ((*option).empty()) return false;
				std::error_code ec;
				auto path = std::filesystem::absolute(*option, ec);
				if (ec || path.native().size() > 4095) return false;
				out = path.string();
				return true;
			};
			if (!resolve(exports, roots.exports) || !resolve(knowledge, roots.knowledge))
				return fail(Errc::invalid, "invalid catalog directory");
			return roots;
		}
	};

	struct DatasetOptions
	{
		args::Command& command;
		String filter{command, "filter", std::string(query::syntax)};
		Option view{command, "representation", "Player records: auto, typed, raw or both", {"view"}, Options::Single};
		Option fields{command, "list", "Comma-separated columns, e.g. type,name,data.ItemType or typed.features",
			{"fields"}, Options::Single};
		Option order{command, "field", std::string(query::sorting), {"order"}, Options::Single};
		args::Flag descending{command, "descending", "Sort a single field highest first", {"desc"}, Options::Single};
		args::ValueFlag<unsigned> offset{
			command, "rows", "Skip this many matching rows", {"offset"}, 0, Options::Single};
		args::ValueFlag<unsigned> limit{
			command, "rows", "Maximum rows (0 to 5000; 0 counts only)", {"limit"}, 100, Options::Single};

		int run(Client const& client, std::string dataset, bool player = false, tools::CatalogRoots const& roots = {},
			std::string const& language = {})
		{
			ReadDataset op;
			op.dataset = std::move(dataset);
			if (player && !filter && !view && !fields && !order && !descending && !offset && !limit)
			{
				if (!client.machine)
				{
					op.filter = "type:player_profile";
					op.fields = {"name", "player_level", "credits", "platinum", "endo", "live", "updated_ms"};
					return client.read<DatasetPage>(std::move(op));
				}
				op.filter = "type:player";
				op.fields = {"data", "updated_ms", "live"};
				op.limit = 1;
				auto page = tools::read<DatasetPage>(client.socket, std::move(op), tools::Clock::now() + 35s);
				if (!page) return error(page.error().operation);
				if (page->rows.size() != 1) return error("player snapshot is unavailable");
				auto& row = page->rows.front();
				auto* data = std::get_if<DatasetPage::Json>(&row[0]);
				if (!data) return error("missing player sources");
				return output(
					[&](auto out)
					{
						out.number("revision", page->cursor.revision);
						out.number("updated_ms", std::get<std::uint64_t>(row[1]));
						out.flag("live", std::get<bool>(row[2]));
						tools::write(out, *data);
					});
			}
			op.filter = *filter;
			op.view = *view;
			op.language = language;
			op.order = *order;
			op.descending = descending;
			op.offset = *offset;
			op.limit = *limit;
			if (fields)
			{
				std::string_view rest = *fields;
				for (;;)
				{
					auto at = rest.find(',');
					op.fields.emplace_back(rest.substr(0, at));
					if (at == rest.npos) break;
					rest.remove_prefix(at + 1);
				}
			}
			if (!op.dataset.empty() && op.dataset != "default" && op.dataset != "all" && !op.dataset.contains(','))
			{
				if (auto ok = roots.bind(std::span(&op, 1), tools::Audience::terminal); !ok)
					return error(ok.error().operation);
				cli::SnapshotRefresh{}.due(client.socket, roots.snapshots);
				return client.read<DatasetPage>(std::move(op));
			}
			std::vector<std::string> names;
			std::string_view rest = op.dataset.empty() ? std::string_view("default") : std::string_view(op.dataset);
			for (;;)
			{
				auto at = rest.find(',');
				names.emplace_back(rest.substr(0, at));
				if (at == rest.npos) break;
				rest.remove_prefix(at + 1);
			}
			auto search = tools::Search::start(client.socket, std::move(op), names,
				tools::Clock::now() +
					35s * (1 + int(roots.snapshots.world.has_value()) + int(roots.snapshots.trader.has_value())),
				tools::Audience::terminal, roots);
			if (!search) return error(search.error().operation);
			cli::SnapshotRefresh{}.due(client.socket, roots.snapshots);
			if (auto ok = search->wait(); !ok) return error(ok.error().operation);
			if (client.machine)
			{
				if (output([&](auto out) { tools::write(out, *search); })) return 1;
			}
			else
				for (auto& item : search->results())
				{
					std::printf("%s:\n", item.name.c_str());
					if (item.page) print(*item.page);
					else std::printf("  Error: %s\n", item.error.c_str());
				}
			return search->failed() || std::fflush(stdout) != 0;
		}
	};

	struct SteamCommands
	{
		Branch group;
		args::Command install{group, "install", "Wrap this game's Steam launch command with its companion"};
		args::Command restore{group, "restore", "Restore the original Steam launch command"};
		Option account{install, "ID", "Steam userdata directory number", {"account"}, Options::Single};
		args::Flag preview{install, "preview", "Check without writing", {"dry-run"}, Options::Single};

		explicit SteamCommands(Branch& parent) : group(parent, "steam", "Manage Steam launch options")
		{
			restore.Add(preview);
		}
	};

	struct CommandsFor
	{
		Game game;
		Branch group;
		args::Command doctor{group, "doctor", "Check installed files, companion health and unresolved incidents"};
		args::Command status{group, "status", "Show game session and overlay state"};
		args::Command incidents{group, "incidents", "List failures, unresolved by default"};
		args::Flag history{incidents, "history", "Include resolved incidents and earlier failure reasons", {"history"},
			Options::Single};
		Option check{incidents, "prefix", "Filter by check name prefix", {"check"}, Options::Single};
		args::Command hud{group, "hud", "Control the status plaque"};
		args::Command overlay{group, "overlay", "Control the game overlay"};
		String visibility{hud, "show|hide", "Visibility", Options::Required};

		CommandsFor(Parser& parser, Game selected, std::string label)
			: game(selected), group(parser, std::string(tools::name(game)), std::move(label))
		{
			overlay.Add(visibility);
		}
		int execute(Parser& parser, Client const& client, bool managed)
		{
			if (doctor) return cli::doctor(client.socket, game, managed, client.machine);
			if (status) return client.read<Session>(ReadSession{game});
			if (incidents)
			{
				auto report = cli::incidents(client.socket, {game, bool(history)}, managed);
				if (!report) return error(report.error().operation);
				if (check) std::erase_if(report->issues, [&](auto& row) { return !row.name.starts_with(*check); });
				return show(*report, client.machine);
			}
			if (hud || overlay)
			{
				if (*visibility != "show" && *visibility != "hide") return error("expected show or hide");
				auto action = hud ? (*visibility == "show" ? Action::hud_show : Action::hud_hide) :
				                    (*visibility == "show" ? Action::overlay_show : Action::overlay_hide);
				return client.command({.game = game, .action = action, .directory = {}, .wait_for_reader = true});
			}
			parser.print_help();
			return 0;
		}
	};

} // namespace

int main(int argc, char** argv)
{
	Parser parser("retinue", "Game data, companion controls and diagnostics.",
		"Example: retinue warframe query relics 'era:Lith' --fields name,vaulted");
	auto global = Options::Global | Options::Single;
	Option endpoint(parser, "path", "Use a different service socket", {"socket"}, global);
	args::Flag json(parser, "json", "Print JSON", {"json"}, global);
	args::CompletionFlag suggestions(parser, {"complete"});
	args::Command completion(parser, "completion", "Generate shell completion");
	String shell(completion, "shell", "bash, zsh, fish, powershell or elvish", Options::Required);
	Branch service(parser, "service", "Manage the user service");
	args::Command install(service, "install", "Install and activate the daemon for this user");
	args::Command service_status(service, "status", "Show daemon version, connections and activity");
	Branch lifetime(service, "lifetime", "Set the worker lifetime for this run without interrupting clients");
	args::Command resident(lifetime, "resident", "Keep the managed worker running until stop or restart");
	args::Command idle(lifetime, "idle", "Retire the managed worker after inactivity");
	String idle_seconds(idle, "seconds", "Positive idle timeout in seconds", Options::Required);
	args::Command restore_lifetime(lifetime, "default", "Restore the configured unit lifetime");
	args::Command paths(parser, "paths", "Show managed locations without contacting the daemon");
	String owner(paths, "application", "Show only this application's paths");
	args::Command logs(parser, "logs", "Read local diagnostic logs without contacting the daemon");
	String log_source(logs, "source", "daemon, companion (Warframe) or all", Options::Required);
	args::ValueFlag<unsigned> log_lines(
		logs, "count", "Recent entries per log (1 to 1000, default 50)", {"lines"}, 50, Options::Single);
	Option log_file(logs, "path", "Read a custom file for one source", {"file"}, Options::Single);
	args::Command mcp(parser, "mcp", "Run the MCP server on standard input and output (read-only by default)");
	CatalogOptions mcp_catalog{mcp};
	SnapshotOptions mcp_files{mcp};
	args::ValueFlag<unsigned> mcp_ttl(mcp, "seconds",
		"Report a bound snapshot as stale after this interval (minimum 60; read-only)", {"file-ttl"}, 0,
		Options::Single);
	args::Flag warframe_player(
		mcp, "warframe-player", "Include personal Warframe datasets only", {"warframe-player"}, Options::Single);
	args::Flag allow_refresh(mcp, "refresh", "Expose public data refresh requests", {"refresh"}, Options::Single);
	args::Flag player(
		mcp, "player", "Include player-specific datasets and the PoE2 session", {"player"}, Options::Single);
	CommandsFor wf(parser, Game::warframe, "Warframe"), poe(parser, Game::poe2, "Path of Exile 2");
	Branch arc(parser, "arc", "ARC Raiders launcher");
	args::Command arc_status(arc, "status", "Show the installation and observation status");
	auto& warframe = wf.group;
	SteamCommands wf_steam(warframe), poe_steam(poe.group);
	Branch gui(warframe, "gui", "Manage the Warframe desktop launcher");
	args::Command gui_install(gui, "install", "Add Retinue for Warframe to the applications menu");
	args::Command gui_status(gui, "status", "Show the launcher, executable, icons and preferences");
	args::Command gui_remove(gui, "uninstall", "Remove the launcher and its icons");
	args::Command refresh(warframe, "refresh", "Refresh selected public sources (default: all metadata)");
	SnapshotOptions refresh_files{refresh};
	args::PositionalList<std::string> provider(refresh, "source",
		"all, nodes, languages, star-chart, exports, manifest, recipes, weapons, warframes, resources, upgrades, wfcd, community, world or trader");
	args::Command datasets(warframe, "datasets", "List available datasets or describe one");
	String selected(datasets, "dataset", "Dataset name");
	args::Command query_cmd(warframe, "query", "Search a dataset, e.g. relics 'era:Lith AND NOT vaulted:true'");
	String source(query_cmd, "dataset", "Dataset, comma-separated names, default (public search) or all");
	DatasetOptions query_options{query_cmd};
	CatalogOptions query_catalog{query_cmd};
	SnapshotOptions query_files{query_cmd};
	Option language(query_cmd, "code", "Preferred announcement language (default: en)", {"lang"}, Options::Single);
	args::ValueFlag<unsigned> file_ttl(query_cmd, "seconds",
		"Refresh missing or expired files (minimum 60; default read-only)", {"file-ttl"}, 0, Options::Single);
	args::ValueFlagList<std::string> export_files(
		query_cmd, "filename", "Select an official items filename (repeatable, managed or local)", {"export-file"});
	args::Flag excluded(
		query_cmd, "include-excluded", "Include hidden Codex entries", {"include-excluded"}, Options::Single);
	args::Command player_cmd(warframe, "player", "Query player records or export the full snapshot with --json");
	DatasetOptions player_options{player_cmd};
	args::Command circuit(warframe, "circuit", "Show the current Normal and Steel Path rewards");
	DatasetOptions circuit_options{circuit};
	args::Command follow(warframe, "watch", "Follow world datasets and report changes per filter");
	SnapshotOptions watch_files{follow};
	follow.Add(file_ttl);
	follow.Add(language);
	args::PositionalList<std::string> specs(
		follow, "dataset[:filter]", "For example fissures:tier=Lith or cycles", Options::Required);
	args::ValueFlag<unsigned> interval(
		follow, "seconds", "Seconds between snapshots, 1 to 86400", {"interval"}, 60, Options::Single);
	args::Flag once(follow, "once", "Show only the first snapshot", {"once"}, Options::Single);
	args::Flag always(follow, "always", "Include unchanged results", {"always"}, Options::Single);
	Option columns(follow, "list", "Comma-separated fields to compare; includes id", {"fields"}, Options::Single);
	Option ordering(follow, "list", std::string(query::sorting), {"order"}, Options::Single);
	args::Command builds(warframe, "builds", "List saved groups or show one group");
	String group(builds, "id", "Include this group's document in JSON output");
	Option after(builds, "token", "Resume with the token from the preceding page", {"after"}, Options::Single);
	args::Command plan(
		warframe, "forma-plan", "Plan polarity changes for YAML builds, a JSON loadout or a saved group");
	String loadout(plan, "file", "FormaLoadout JSON file or - for stdin");
	args::ValueFlagList<std::string> configs(
		plan, "file", "YAML equipment and builds (repeat for independent plans)", {"config"});
	Option save_plan(plan, "file", "Write a reusable plan (default with --config: first input stem.plan.yml)",
		{"output"}, Options::Single);
	args::ValueFlag<unsigned> budget(plan, "count", "Override the Forma budget", {"max-forma"}, Options::Single);
	args::Flag omni(plan, "allow-omni", "Allow universal polarities", {"allow-omni"});
	args::Flag umbral(plan, "allow-umbral-forma", "Allow Umbral Forma", {"allow-umbral-forma"});
	args::Flag prefer(plan, "prefer-omni", "Prefer universal polarities when tied", {"prefer-omni"});
	args::Flag report(plan, "visualize", "Also write a standalone report", {"visualize"});
	args::Command visualize(warframe, "visualize", "Render a Forma configuration or saved plan offline");
	String document(visualize, "file", "YAML configuration or plan file", Options::Required);
	Option report_path(visualize, "file", "Report destination", {"output"}, Options::Single);
	args::Flag svg(plan, "svg", "Render SVG instead of HTML", {"svg"});
	args::Flag open_report(plan, "open", "Open the report after writing", {"open"});
	visualize.Add(svg);
	visualize.Add(open_report);
	Option saved(plan, "id", "Use a saved group", {"group"}, Options::Single);
	args::ValueFlag<std::uint64_t> saved_revision(plan, "n", "Required group revision", {"revision"}, Options::Single);
	args::ValueFlag<std::uint64_t> stored(
		plan, "stamp", "Read a stored result without recalculating", {"stored"}, Options::Single);
	args::Command stats(warframe, "build-stats", "Calculate metrics for a build, equipment or saved selection");
	String selections(stats, "item", "Exact name, definition path, owned ID, ReadStats JSON file or - for stdin");
	Option buildset(stats, "file", "Slot-keyed JSON file or - for stdin", {"buildset"}, Options::Single);
	Option target(stats, "slot", "Slot to evaluate (default: item)", {"target"}, Options::Single);
	args::ValueFlagList<std::string> members(stats, "slot=item", "Add equipment to the buildset", {"with"});
	args::ValueFlag<unsigned> config(
		stats, "n", "Target config index (0 = A, default: active)", {"config"}, Options::Single);
	args::ValueFlagList<std::string> overrides(stats, "slot=index", "Select another member's config", {"config-for"});
	args::Flag unmodded(stats, "unmodded", "Use a catalog target without upgrades", {"unmodded"});
	args::Flag bounds(stats, "bounds", "Include inactive, lower and upper states", {"bounds"});
	args::ValueFlag<unsigned> armor(stats, "n", "Neutral target armor", {"armor"}, Options::Single);
	args::ValueFlagList<std::string> effects(stats, "effect=stacks", "Set a conditional effect", {"effect"});
	args::Command quote(warframe, "quote", "Read the current platinum price by market slug");
	String slug(quote, "slug", "Market slug, as listed by query market", Options::Required);
	args::Command market(warframe, "market", "Quote matching public items (up to 20 unless --limit is given)");
	String market_filter(market, "filter", std::string(query::syntax), Options::Required);
	args::ValueFlag<unsigned> market_limit(
		market, "rows", "Quote 0 to 100 matches (0 counts only)", {"limit"}, 20, Options::Single);
	args::ValueFlag<unsigned> market_offset(market, "rows", "Skip this many matches", {"offset"}, 0, Options::Single);
	args::ValueFlag<unsigned> ttl(
		market, "seconds", "Maximum cached price age (minimum 60)", {"ttl"}, 60, Options::Single);
	args::Flag market_refresh(
		market, "refresh", "Request fresh prices for the selected items", {"refresh"}, Options::Single);
	Option market_order(market, "field", std::string(query::sorting), {"order"}, Options::Single);
	args::Command collectors(warframe, "collectors", "Read live inventory and debug collector counters");
	args::Flag monitor(collectors, "watch", "Sample once per second", {'w', "watch"}, Options::Single);
	args::ValueFlag<unsigned> duration(
		collectors, "seconds", "Watch duration (1 to 1800, default 60)", {"seconds"}, 60, Options::Single);
	Option stop_monitor(collectors, "id", "Stop an active watch", {"stop"}, Options::Single);
	args::Command capture(warframe, "capture-rewards", "Arm or cancel a relic reward observation");
	String directory(capture, "directory", "Destination for the next reward capture");
	args::Flag cancel(capture, "cancel", "Cancel the armed capture", {"cancel"}, Options::Single);
	args::ValueFlag<unsigned> timeout(
		capture, "seconds", "Capture deadline (1 to 86400)", {"timeout"}, 300, Options::Single);
	args::Command calendar(warframe, "calendar", "Show current cycles, activities and upcoming events");
	args::Command progress(poe.group, "session", "Show character, area and session progress");
	args::Command events(poe.group, "events", "Show recent session changes");
	args::Command foundry(warframe, "foundry", "Show recipe and ingredient coverage");
	args::Command fissures(warframe, "fissures", "List active Void fissures");
	Branch notifications(warframe, "notifications", "Show or change fissure notifications");
	args::Flag watch(foundry, "watch", "Keep printing updates", {'w', "watch"}, Options::Single);
	args::Command* streams[]{&fissures, &notifications, &calendar, &progress, &events};
	for (auto* command : streams) command->Add(watch);
	args::Command session_only(notifications, "session", "Notify while the desktop app is open");
	args::Command persistent(notifications, "persistent", "Notify even when the desktop app is closed");
	args::Command off(notifications, "off", "Disable notifications");
	args::Group edit;
	Option mutation(edit, "id", "Retry an unconfirmed edit", {"mutation-id"}, Options::Single);
	args::ValueFlag<std::uint64_t> revision(edit, "n", "Edit only this revision", {"if-revision"}, Options::Single);
	for (auto* mode : {&session_only, &persistent, &off}) mode->Add(edit);
	if (argc == 1)
	{
		parser.print_help();
		return 0;
	}
	if (auto code = parser.parse(argc, argv)) return *code;
	if (completion)
		return completion_script(
			*shell, std::filesystem::path(argv[0]).filename() == "retinued" ? "retinued" : "retinue");
	if (logs)
	{
		if (endpoint) return error("local logs do not use a socket");
		if (log_file && (*log_file).empty()) return error("empty log path");
		auto reports = cli::read_logs(*log_source, *log_lines, *log_file);
		if (!reports) return error(reports.error().operation);
		if (json)
		{
			if (output([&](auto out) { cli::write_logs(out, *reports); })) return 1;
		}
		else
			for (auto& report : *reports) print(report);
		return std::fflush(stdout) || std::ranges::any_of(*reports, [](auto& report) { return !report.result; });
	}
	if (paths)
	{
		auto reports = cli::inspect_locations(*owner, endpoint ? *endpoint : retinue::service::endpoint());
		if (!reports) return error(reports.error().operation);
		if (json)
			return output(
				[&](auto root)
				{
					auto apps = root.array("applications");
					for (auto& report : *reports)
					{
						auto app = root.add(apps);
						app.text("app", report.app);
						auto rows = app.array("paths");
						for (auto& path : report.paths)
						{
							auto row = app.add(rows);
							row.text("kind", path.entry.kind);
							row.text("path", path.entry.path.native());
							row.text("status", path.status);
							if (!path.type.empty()) row.text("type", path.type);
							auto links = row.array("links");
							for (auto& link : path.links)
							{
								auto item = row.add(links);
								item.text("path", link.path.native());
								item.text("target", link.target.native());
							}
						}
					}
				});
		for (auto& report : *reports)
		{
			std::puts(std::format("{}:", report.app).c_str());
			if (report.paths.empty()) std::puts("  No managed paths");
			for (auto& row : report.paths)
			{
				std::puts(std::format("  {:<8} {} ({})", row.entry.kind, row.entry.path.native(),
					row.type.empty() ? row.status : row.type)
						.c_str());
				for (auto& link : row.links) std::printf("    %s -> %s\n", link.path.c_str(), link.target.c_str());
			}
		}
		return 0;
	}
	for (auto* steam : {&wf_steam, &poe_steam})
		if (steam->install || steam->restore)
		{
			if (endpoint) return error("Steam setup does not use a socket");
			auto report =
				cli::steam_setup(steam == &wf_steam, bool(steam->restore), bool(steam->preview), *steam->account);
			if (!report) return error(report.error().operation);
			auto action = steam->install ? "install" : "restore";
			if (json)
				return output(
					[&](auto root)
					{
						root.text("config", report->config);
						root.text("action", action);
						root.flag("preview", bool(steam->preview));
						root.flag("changes_options", report->changed);
					});
			std::printf("Steam launch options: %s%s%s (%s)\n", steam->preview ? "preview " : "", action,
				report->changed ? "" : " (already restored)", report->config.c_str());
			return 0;
		}
	if (gui_install || gui_status || gui_remove)
	{
		using Action = cli::GuiAction;
		if (endpoint) return error("desktop launcher commands do not use a socket");
		auto report = cli::gui(gui_install ? Action::install : gui_remove ? Action::uninstall : Action::status);
		if (!report) return error(report.error().operation);
		if (json)
			return output(
				[&](auto out)
				{
					out.text("state", report->state);
					out.flag("available", report->available);
					out.text("desktop", report->desktop.string());
					out.text("executable", report->binary.string());
					out.text("icon", report->icon.string());
					out.text("preferences", report->preferences.string());
				});
		std::printf("Warframe launcher: %.*s\n  Desktop: %s\n  Executable: %s%s\n  Icon: %s\n  Preferences: %s\n",
			int(report->state.size()), report->state.data(), report->desktop.c_str(), report->binary.c_str(),
			report->available ? "" : " (not available)", report->icon.c_str(), report->preferences.c_str());
		return 0;
	}
	auto* override = std::getenv("RETINUE_SERVICE_SOCKET");
	bool managed = !endpoint && !(override && *override);
	Client client{endpoint ? args::get(endpoint) : retinue::service::endpoint(), bool(json)};
	if (mcp)
	{
		if (json) return error("MCP uses JSON-RPC over stdio");
		auto roots = mcp_catalog.roots();
		if (!roots) return error(roots.error().operation);
		if (player && warframe_player) return error("choose --player or --warframe-player");
		auto files = mcp_files.files(*mcp_ttl);
		if (!files) return error(files.error().operation);
		roots->snapshots = std::move(*files);
		auto audience = player          ? tools::Audience::player :
		                warframe_player ? tools::Audience::warframe :
		                                  tools::Audience::catalog;
		return retinue::cli::serve(client.socket, audience,
			allow_refresh ? tools::RefreshAccess::allow : tools::RefreshAccess::deny, std::move(*roots));
	}
	if (collectors)
	{
		using A = ReadCollectors::Action;
		if (monitor && stop_monitor) return error("--stop cannot be used with --watch");
		if (duration && !monitor) return error("--seconds requires --watch");
		if (monitor && (!args::get(duration) || args::get(duration) > 1800))
			return error("--seconds must be 1 to 1800");
		ReadCollectors request{A::snapshot};
		if (monitor) request = {A::start, args::get(duration)};
		if (stop_monitor) request = {A::stop, 0, args::get(stop_monitor)};
		auto channel = Connection::connect(client.socket);
		if (!channel) return error(channel.error().operation);
		for (;;)
		{
			auto result = tools::collect(*channel, request, tools::Clock::now() + 9s);
			if (!result) return error(result.error().operation);
			if (int code = show(*result, client.machine)) return code;
			if (!result->watch || result->watch->state != CollectorReport::Job::State::running) return 0;
			request = {A::next, 0, result->watch->id};
		}
	}
	if (resident || idle || restore_lifetime)
	{
		SetLifetime change{};
		if (resident) change.idle_seconds = 0;
		if (idle)
		{
			auto const& text = *idle_seconds;
			unsigned value{};
			auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
			if (ec != std::errc{} || end != text.data() + text.size() || !value)
				return error("idle timeout must be a positive whole number of seconds");
			change.idle_seconds = value;
		}
		auto response = tools::invoke(client.socket, change, tools::Clock::now() + 5s);
		if (!response) return error(response.error().operation);
		if (!*response)
		{
			if (response->error() == Fault::invalid) return error("lifetime changes require a managed daemon");
			if (response->error() == Fault::incompatible)
				return error("the supervisor does not support live lifetime changes");
			return error(describe(response->error()));
		}
		return show(std::get<ServiceStatus>(**response), client.machine);
	}
	if (service_status)
	{
		if (auto state = retinue::cli::availability(managed, client.socket))
		{
			if (json)
			{
				if (output([&](auto root) { root.text("state", state->state); })) return 1;
			}
			else std::puts(state->detail);
			return state->failed;
		}
		return client.read<ServiceStatus>(ReadService{});
	}
	if (install)
	{
		if (json || endpoint) return error("service install takes no options");
		auto const& executable = session::installed_executable();
		if (!executable) return error(executable.error().operation);
		auto prefix = std::filesystem::path(*executable).parent_path().parent_path();
		auto helper = prefix / "libexec/retinue-install-service";
		::execl(helper.c_str(), helper.c_str(), prefix.c_str(), nullptr);
		return error("cannot run the installed service helper");
	}
	if (refresh)
	{
		auto files = refresh_files.files();
		if (!files) return error(files.error().operation);
		return client.refresh(*provider, *files);
	}
	if (datasets) return describe_datasets(*selected, json);
	if (query_cmd)
	{
		auto roots = query_catalog.roots();
		if (!roots) return error(roots.error().operation);
		auto files = query_files.files(*file_ttl);
		if (!files) return error(files.error().operation);
		roots->snapshots = std::move(*files);
		roots->files = export_files.Get();
		roots->include_excluded = bool(excluded);
		return query_options.run(client, *source, false, *roots, *language);
	}
	if (player_cmd) return player_options.run(client, "player", true);
	if (circuit) return circuit_options.run(client, "circuit");
	if (follow)
	{
		auto files = watch_files.files(*file_ttl);
		if (!files) return error(files.error().operation);
		auto result = cli::watch_world(
			client.socket, client.machine, *specs, *columns, *ordering, *interval, once, always, *files, *language);
		if (!result) return error(result.error().operation);
		return *result;
	}
	if (session_only || persistent || off)
	{
		if (watch) return error("--watch requires a read");
		auto id = mutation ? args::get(mutation) : mutation_id();
		if (id.empty()) return error("missing mutation ID");
		std::optional<std::uint64_t> expected;
		if (revision) expected = args::get(revision);
		auto mode = off ? Mode::off : persistent ? Mode::persistent : Mode::session;
		auto result = tools::invoke(client.socket, SetNotifications{id, expected, mode}, tools::Clock::now() + 35s);
		if (!result)
		{
			std::fprintf(stderr, "Unconfirmed edit: --mutation-id %s\n", id.c_str());
			return error(result.error().operation);
		}
		if (!*result) return error(describe(result->error()));
		return show(std::get<Notifications>(**result), json);
	}
	if (quote)
	{
		if (!valid_slug(*slug)) return error("invalid market slug");
		return client.read<Sale>(ReadQuote{*slug});
	}
	if (market)
	{
		std::optional<unsigned> limit;
		if (market_limit) limit = *market_limit;
		auto batch = cli::market_quotes(
			client.socket, *market_filter, *market_order, *market_offset, limit, *ttl, market_refresh);
		if (!batch) return error(batch.error().operation);
		int status = client.machine ? output(
										  [&](auto out)
										  {
											  out.number("failed", batch->failed);
											  tools::write_rows(out, batch->page);
										  }) :
		                              show(batch->page, false);
		return status || (batch->failed && batch->failed == batch->page.rows.size());
	}
	if (builds)
	{
		if (group && after) return error("cannot combine a group ID with --after");
		return client.read<Builds>(ReadBuilds{*group, *after});
	}
	if (stats)
	{
		std::error_code ec;
		if (selections && (*selections == "-" || (!selections.Get().starts_with("/Lotus/") &&
													 std::filesystem::is_regular_file(*selections, ec))))
		{
			if (buildset || target || members || config || overrides || unmodded || bounds || armor || effects)
				return error("use --buildset for a slot-keyed file; ReadStats already includes all options");
			return client.document<BuildStats>(*selections, stats_document);
		}
		cli::StatsOptions options{*selections, target ? *target : "item", members.Get(), overrides.Get(), effects.Get(),
			unmodded, bounds, *armor};
		if (config) options.configs.push_back(options.target + "=" + std::to_string(*config));
		std::optional<std::string> bytes;
		if (buildset)
		{
			auto file = *buildset == "-" ? files::read(STDIN_FILENO, max_frame) : files::read(*buildset, max_frame);
			if (!file) return error(file.error().operation);
			bytes = std::move(*file);
		}
		auto op = cli::buildset(options, bytes);
		if (!op) return error(op.error().operation);
		return client.read<BuildStats>(std::move(*op));
	}
	if (visualize) return cli::forma::visualize(*document, *report_path, client.machine, svg, open_report);
	if (plan)
	{
		cli::forma::Options options;
		options.configs = configs.Get();
		options.output = *save_plan;
		options.file = *loadout;
		options.omni = omni;
		options.umbral = umbral;
		options.prefer = prefer;
		options.visualize = report || open_report || svg;
		options.open = open_report;
		options.svg = svg;
		if (budget) options.budget = *budget;
		if (saved || saved_revision || stored)
		{
			if (!saved || saved->empty() || !saved_revision || !*saved_revision)
				return error("use --group ID --revision N");
			options.saved.emplace(*saved, *saved_revision);
			if (stored)
			{
				if (!*stored || *stored > INT64_MAX) return error("use a valid plan stamp from warframe builds");
				options.stamp = *stored;
			}
		}
		return cli::forma::plan(client.socket, client.machine, std::move(options));
	}
	if (capture)
	{
		if (cancel)
		{
			if (directory || timeout) return error("--cancel takes no directory or timeout");
			return client.command({Game::warframe, Action::cancel_capture, {}});
		}
		if (!directory || (*directory).empty()) return error("expected a directory or --cancel");
		if (*timeout < 1 || *timeout > 86400) return error("timeout must be between 1 and 86400 seconds");
		std::error_code ec;
		auto path = std::filesystem::absolute(*directory, ec);
		if (ec) return error("cannot resolve capture directory");
		return client.command({Game::warframe, Action::capture_rewards, path.string(), *timeout * 1000});
	}
	if (progress) return client.subscribe(tools::Feed::exile, watch);
	if (events) return client.subscribe(tools::Feed::events, watch);
	if (calendar) return client.subscribe(tools::Feed::calendar, watch);
	if (foundry) return client.subscribe(tools::Feed::foundry, watch);
	if (fissures) return client.subscribe(tools::Feed::fissures, watch);
	if (notifications)
		return watch ? client.subscribe(tools::Feed::notifications, true) :
		               client.read<Notifications>(ReadNotifications{});
	if (arc_status) return retinue::arc::status(json);
	for (auto* group : {&wf, &poe})
		if (group->group) return group->execute(parser, client, managed);
	parser.print_help();
	return 0;
}
