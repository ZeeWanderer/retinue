#include <algorithm>
#include <chrono>
#include <cerrno>
#include <args.hxx>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utility>

import retinue.arguments;
import retinue.connection;
import retinue.paths;
import retinue.locations;
import retinue.document;
import retinue.poe2.companion.host;

namespace
{
	using namespace retinue;
	constexpr session::Replacement replacement{"poe2companion", "POE2COMPANION_DEV_RELOAD", "POE2COMPANION_RELOAD_FD",
		2, [](std::string_view state) { return poe2::companion::Handoff::decode(state).has_value(); }};

	int error(Error e)
	{
		std::fprintf(stderr, "poe2companion: %.*s", int(e.operation.size()), e.operation.data());
		if (e.detail) std::fprintf(stderr, " (error %u)", e.detail);
		std::fputc('\n', stderr);
		return 1;
	}

	int print(Result<std::string> data)
	{
		if (!data) return error(data.error());
		return std::puts(data->c_str()) < 0 ? 1 : 0;
	}

	int observe(char** argv, char** command, std::optional<pid_t> pid, bool overlay,
		std::optional<session::Resume> const& prior)
	{
		auto lifetime = session::Lifetime::start(replacement, argv, command, prior);
		if (!lifetime) return error(lifetime.error());
		auto& run = **lifetime;
		auto paths = session::Paths::discover();
		if (!paths) return error(paths.error());
		auto data = poe2::companion::Workspace::open(paths->config / "games/poe2/companion");
		compute::Executor executor(2, 3);
		poe2::companion::Observer observer(pid);
		poe2::companion::Handoff saved;
		if (prior)
		{
			auto decoded = poe2::companion::Handoff::decode(prior->state);
			if (!decoded) return error(decoded.error());
			saved = std::move(*decoded);
		}
		poe2::companion::Client client(saved.visibility);
		poe2::companion::Host host(executor, std::move(data), overlay, std::move(saved));
		run.before_exec([&]() noexcept { host.release(); });
		session::Poll poll;
		for (;;)
		{
			std::optional<std::string> checkpoint;
			auto now = poe2::companion::Clock::now();
			auto sample = observer.advance(executor, now);
			if (!sample) return error(sample.error());
			if (*sample)
			{
				auto stamp = std::chrono::system_clock::now().time_since_epoch();
				client.observe(
					std::move(**sample), std::chrono::duration_cast<std::chrono::milliseconds>(stamp).count());
			}
			client.advance(now, poll);
			if (auto ok = host.advance(client, now); !ok)
			{
				error(ok.error());
				host.recover(now);
			}
			if (run.pending() && !client.busy() && !host.holding())
			{
				auto state = host.checkpoint(client);
				if (!state) return error(state.error());
				checkpoint = std::move(*state);
			}
			auto code = run.advance(checkpoint);
			if (!code) return error(code.error());
			if (*code) return **code;
			poll.clear();
			std::optional<poe2::companion::Time> until;
			run.watch(poll, until);
			observer.watch(poll, until);
			client.watch(poll, until);
			if (auto ok = host.wait(poll, until); !ok)
			{
				error(ok.error());
				host.recover(poe2::companion::Clock::now());
			}
		}
	}
} // namespace

int main(int argc, char** argv)
{
	using namespace retinue::arguments;
	if (argc == 2 && std::string_view(argv[1]) == "--reload-check") return replacement.check() ? 0 : 1;
	auto prior = replacement.resume();
	if (!prior) return error(prior.error());
	if (auto* command = launch_command(argc, argv)) return observe(argv, command, {}, true, *prior);
	Parser cli("poe2companion", "Observe a running Path of Exile 2 session or launch one.",
		"POE2COMPANION_DEV_RELOAD=0 disables automatic replacement.");
	cli.RequireCommand(false);
	args::ValueFlag<pid_t> target(cli, "pid", "Select the running process", {"pid"}, Options::Single);
	args::Flag quiet(cli, "no-overlay", "Collect data without displaying panels", {"no-overlay"}, Options::Single);
	args::Command launch(cli, "launch", "Start the game: launch -- COMMAND [ARGS]...");
	args::Command probe(cli, "probe", "Report the detected game");
	probe.Add(target);
	args::Command paths(cli, "paths", "List local paths");
	Branch previews(cli, "preview", "Render example panels");
	args::Command list(previews, "list", "List previews");
	args::Command image(previews, "image", "Render a PNG");
	String panel(image, "panel", "Preview name", Options::Required);
	String file(image, "output.png", "Destination", Options::Required);
	if (auto code = cli.parse(argc, argv)) return *code;
	std::optional<pid_t> pid;
	if (target)
	{
		if (args::get(target) <= 0 || (!probe && !cli.at_root())) return 2;
		pid = args::get(target);
	}
	if (cli.at_root()) return observe(argv, nullptr, pid, !quiet, *prior);
	if (*prior) return error({Errc::invalid, "unexpected companion handoff"});
	if (probe)
	{
		auto found = session::discover(poe2::policy(), pid);
		if (!found) return error(found.error());
		if (found->game) std::printf("Path of Exile 2 (pid %d)\n", found->game->process.pid);
		else std::puts("Path of Exile 2 not running");
		return 0;
	}
	if (paths)
	{
		auto roots = session::Paths::discover();
		if (!roots) return error(roots.error());
		json::Document doc;
		json::Object out{doc, doc.root};
		out.text("app", "poe2companion");
		auto array = out.array("paths");
		for (auto& [key, value] : session::locations(*roots, "poe2companion", service::endpoint()))
		{
			auto entry = out.add(array);
			entry.text("kind", key);
			entry.text("path", value.native());
		}
		return print(doc.encode());
	}
	if (list)
		return std::puts(
				   "reading\ninspect-reading\nitem-miss\nitem-unknown\ncatalog-failed\nevaluate\ninspect\nestimate\nestimate-loading\nestimate-details\nestimate-details-loading\n"
				   "searching\nresults\nlong-results\npage-failed\nlisting-preview\nexchange-loading\n"
				   "armour\narmour-preview\narmour-estimate\narmour-advanced\narmour-settings\narmour-market\narmour-finder\narmour-peers\nweapon\ngem-auto\nmixed-results\nunique-choices\nunique-picked\nexchange\n"
				   "market\nmarket-search\nmarket-edit\nmarket-folders\nmarket-folder\nmarket-alerts\nmarket-links\nmarket-exchange\nmarket-lots\nmarket-saved-item\nmarket-filters\nmarket-results\n"
				   "notes\nnote-read\nnote-wheel\nstash-wheel\ncommand-wheel\nnote-edit\nnote-preview\n"
				   "tip-evaluate\ntip-inspect\ntip-market\ntip-price\ntip-dps\n"
				   "hud\nsession\nsession-areas\nsession-mini\nsession-mini-areas\nsession-mini-trades\nsession-mini-closing\nsession-afk\n"
				   "session-afk-mini\nsession-afk-trades\n"
				   "settings\nkeyboard\nprofiles\nwarnings\nwarnings-other\nwaystone\nwaystone-edit\npresets\n"
				   "offers\ntrade-offers\ntrade-stash\ntrade-compact\ntrade-details\ntrade-window\ntrade-replies\ntrade-reply-edit\ntrade-whisper\ntrade-history\ntrade-history-restart") <
		       0;
	if (image)
	{
		auto result = poe2::companion::preview(args::get(panel), args::get(file));
		return result ? 0 : error(result.error());
	}
	cli.print_help();
	return previews ? 0 : 2;
}
