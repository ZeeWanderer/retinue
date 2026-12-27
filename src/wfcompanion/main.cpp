#include <algorithm>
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
import retinue.warframe.process;
import retinue.wf.client;
import retinue.wf.host;
import retinue.wf.log_p;

namespace
{
	using namespace retinue;
	constexpr session::Replacement replacement{
		"wfcompanion", "WFCOMPANION_DEV_RELOAD", "WFCOMPANION_RELOAD_FD", 3, wf::Handoff::compatible};

	int error(Error e)
	{
		std::fprintf(stderr, "wfcompanion: %.*s", int(e.operation.size()), e.operation.data());
		if (e.detail) std::fprintf(stderr, " (error %u)", e.detail);
		std::fputc('\n', stderr);
		return 1;
	}

	int print(Result<std::string> data)
	{
		if (!data) return error(data.error());
		return std::puts(data->c_str()) < 0 ? 1 : 0;
	}

	int paths(bool logs)
	{
		auto roots = session::Paths::discover();
		if (!roots) return error(roots.error());
		auto log = session::companion_log(*roots);
		if (!logs)
		{
			json::Document doc;
			json::Object out{doc, doc.root};
			out.text("app", "wfcompanion");
			auto array = out.array("paths");
			for (auto& [key, value] : session::locations(*roots, "wfcompanion", service::endpoint()))
			{
				auto entry = out.add(array);
				entry.text("kind", key);
				entry.text("path", value.native());
			}
			return print(doc.encode());
		}

		std::puts(log.c_str());
		session::Fd file(::open(log.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
		if (file.get() < 0 && errno == ENOENT) return 0;
		struct stat info{};
		if (file.get() < 0 || ::fstat(file.get(), &info) || !S_ISREG(info.st_mode))
			return error({Errc::io, "open companion log"});
		auto start = std::max<off_t>(info.st_size - (1 << 20), 0);
		std::string data(info.st_size - start, '\0');
		auto n = ::pread(file.get(), data.data(), data.size(), start);
		if (n < 0) return error({Errc::io, "read companion log"});
		data.resize(n);
		if (data.ends_with('\n')) data.pop_back();
		if (data.empty()) return 0;
		unsigned count{};
		auto first = data.size();
		while (first && count < 100) count += data[--first] == '\n';
		if (data[first] == '\n') ++first;
		return std::puts(data.c_str() + first) < 0 ? 1 : 0;
	}

	int observe(char** argv, char** command, std::optional<pid_t> pid, std::optional<session::Resume> const& prior)
	{
		auto lifetime = session::Lifetime::start(replacement, argv, command, prior);
		if (!lifetime) return error(lifetime.error());
		auto& run = **lifetime;
		wf::Handoff saved;
		if (prior)
		{
			auto decoded = wf::Handoff::decode(prior->state);
			if (!decoded) return error(decoded.error());
			saved = std::move(*decoded);
		}
		auto owner = wf::Collector::start(pid, std::move(saved.inventory));
		if (!owner) return error(owner.error());
		auto& collector = **owner;
		// Even simultaneous equipment and capture jobs leave room for live UI reads.
		compute::Executor executor(2, 3);
		wf::Client client(executor, saved.visibility);
		wf::Host host(executor);
		wf::Log log(executor, prior.has_value());
		run.before_exec(
			[&]() noexcept
			{
				host.release();
				client.release_helpers();
				log.flush("reload.exec");
			});
		session::Poll poll;
		for (;;)
		{
			auto paused = collector.paused();
			auto report = collector.next();
			if (!report) return error(report.error());
			if (*report)
			{
				client.observe(std::move(**report));
			}
			std::optional<std::string> state;
			if (run.pending() && paused && !host.holding() && !client.holding())
			{
				auto data = client.checkpoint();
				if (!data) return error(data.error());
				state = std::move(*data);
			}
			auto code = run.advance(state);
			if (!code) return error(code.error());
			if (*code) return **code;
			collector.pause(run.pending() && !host.holding() && !client.holding());
			auto now = wf::Clock::now();
			client.advance(now, poll, host.dismissed());
			host.advance(client.presence(), client.relics(), client.ducats(), now);
			client.images(host.take_outcomes());
			log.observe(client, host.presented(), run.pending());
			poll.clear();
			std::optional<wf::Clock::time_point> until;
			run.watch(poll, until);
			client.watch(poll, until);
			log.watch(poll);
			(void)poll.add(collector.fd());
			if (auto ok = host.wait(poll, until); !ok) return error(ok.error());
		}
	}

	struct Preview
	{
		args::Command command;
		arguments::String type{command, "type", "Preview name or all", args::Options::Required};
		arguments::String output{command, "output", "Output file or directory", args::Options::Required};
		arguments::Option background{command, "image", "Background image", {"background"}, args::Options::Single};
		Preview(args::Group& parent, char const* name, char const* help) : command(parent, name, help) {}
	};
} // namespace

int main(int argc, char** argv)
{
	using namespace retinue::arguments;
	if (argc == 2 && std::string_view(argv[1]) == "--reload-check") return replacement.check() ? 0 : 1;
	auto prior = replacement.resume();
	if (!prior) return error(prior.error());
	if (auto* command = launch_command(argc, argv)) return observe(argv, command, {}, *prior);

	Parser cli("wfcompanion", "Observe a running Warframe session or launch one.",
		"WFCOMPANION_DEV_RELOAD=0 disables automatic replacement.");
	cli.RequireCommand(false);
	args::ValueFlag<pid_t> target(cli, "pid", "Select the running process", {"pid"}, Options::Single);
	args::Command launch(cli, "launch", "Start the game: launch -- COMMAND [ARGS]...");
	args::Command probe(cli, "probe", "Report the detected game");
	probe.Add(target);
	args::Command capture(cli, "screenshot", "Capture the game window");
	String destination(capture, "output.png", "Output file", Options::Required);
	args::Command ocr(cli, "relic-ocr", "Read reward slots or a selection era from a file or the game window");
	args::Flag selection(ocr, "selection", "Read the selection era instead of rewards", {"selection"}, Options::Single);
	String source(ocr, "image", "Saved screenshot instead of a live capture");
	Branch previews(cli, "preview", "Render example overlays");
	args::Command list(previews, "list", "List previews");
	args::Flag animated(list, "animated", "Only show animated previews", {"animated"}, Options::Single);
	args::Command replay(
		previews, "replay", "Open an interactive relic screenshot (Ctrl+Tab to interact, Escape to close)");
	String frame(replay, "image", "Saved screenshot", Options::Required);
	args::Flag replay_selection(
		replay, "selection", "Read the selection era instead of rewards", {"selection"}, Options::Single);
	Preview image(previews, "image", "Render a PNG");
	Option era(image.command, "era", "Relic era for relic-suggestions", {"era"}, Options::Single);
	Option scan(image.command, "image", "Read relics from a saved screenshot", {"scan"}, Options::Single);
	Preview video(previews, "video", "Render a WebM");
	args::Command files(cli, "paths", "List local paths");
	args::Command logs(cli, "logs", "Show recent companion logs");
	if (auto code = cli.parse(argc, argv)) return *code;

	std::optional<pid_t> pid;
	if (target)
	{
		if (args::get(target) <= 0 || (!probe && !cli.at_root()))
		{
			std::fputs("wfcompanion: --pid requires a positive process ID in observation or probe mode\n", stderr);
			return 2;
		}
		pid = args::get(target);
	}
	if (cli.at_root()) return observe(argv, nullptr, pid, *prior);
	if (*prior) return error({Errc::invalid, "unexpected companion handoff"});
	if (probe)
	{
		auto state = session::discover(warframe::policy(), pid);
		return state ? print(wf::describe(*state)) : error(state.error());
	}
	if (capture)
	{
		auto saved = wf::screenshot(args::get(destination).c_str());
		return saved ? (std::puts(saved->c_str()) < 0 ? 1 : 0) : error(saved.error());
	}
	if (ocr)
	{
		auto kind = selection ? warframe::Signal::selection : warframe::Signal::rewards;
		auto labels = wf::recognize({kind, wf::Clock::now(), {}}, source ? args::get(source).c_str() : nullptr);
		if (!labels) return error(labels.error());
		json::Document doc;
		json::Object out{doc, doc.root};
		if (selection) out.text("era", labels->era);
		else
		{
			auto slots = out.array("rewards");
			for (auto& name : labels->names) out.add(slots).text("name", name);
		}
		return print(doc.encode());
	}
	if (list)
	{
		wf::list_previews(animated);
		return 0;
	}
	if (replay)
	{
		auto result = wf::replay(args::get(frame).c_str(), replay_selection);
		return result ? 0 : error(result.error());
	}
	if (image.command || video.command)
	{
		auto& selected = video.command ? video : image;
		auto result = wf::preview(video.command, args::get(selected.type), args::get(selected.output).c_str(),
			selected.background ? args::get(selected.background).c_str() : nullptr,
			era ? args::get(era).c_str() : nullptr, scan ? args::get(scan).c_str() : nullptr);
		return result ? 0 : error(result.error());
	}
	if (files || logs) return paths(logs);
	if (previews)
	{
		cli.print_help();
		return 0;
	}
	std::fputs("wfcompanion: expected launch -- COMMAND [ARGS]...\n", stderr);
	return 2;
}
