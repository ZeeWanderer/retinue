#include <args.hxx>
#include <chrono>
#include <cstdio>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

import retinue.arc.status;
import retinue.arguments;
import retinue.launch;

namespace
{
	using namespace retinue;
	constexpr session::Replacement reload{"arccompanion", "ARCCOMPANION_DEV_RELOAD", "ARCCOMPANION_HANDOFF", 1,
		[](std::string_view state) { return state == "{}"; }};

	int report(Error e)
	{
		std::fprintf(stderr, "arccompanion: %.*s", int(e.operation.size()), e.operation.data());
		if (e.detail) std::fprintf(stderr, " (error %u)", e.detail);
		std::fputc('\n', stderr);
		return 1;
	}

	int launch(char** argv, char** command, std::optional<session::Resume> const& prior)
	{
		auto run = session::Lifetime::start(reload, argv, command, prior);
		if (!run) return report(run.error());
		session::Poll poll;
		for (;;)
		{
			auto code = (*run)->advance("{}");
			if (!code) return report(code.error());
			if (*code) return **code;
			poll.clear();
			std::optional<session::Poll::Clock::time_point> until;
			(*run)->watch(poll, until);
			if (auto result = poll.wait(until); !result) return report(result.error());
		}
	}

} // namespace

int main(int argc, char** argv)
{
	using namespace retinue::arguments;
	if (argc == 2 && std::string_view(argv[1]) == "--reload-check") return reload.check() ? 0 : 1;
	auto prior = reload.resume();
	if (!prior) return report(prior.error());
	if (auto* command = launch_command(argc, argv)) return launch(argv, command, *prior);
	if (*prior) return report({Errc::invalid, "reload handoff requires launch mode"});
	Parser cli("arccompanion", "ARC Raiders launcher.", "ARCCOMPANION_DEV_RELOAD=0 disables automatic reload.");
	args::Command run(cli, "launch", "Start the game: launch -- COMMAND [ARGS]...");
	args::Command paths(cli, "paths", "List local paths");
	args::Command state(cli, "status", "Show the installation and observation status");
	args::Flag json(state, "json", "Print JSON", {"json"}, Options::Single);
	paths.Add(json);
	if (auto code = cli.parse(argc, argv)) return *code;
	if (state) return retinue::arc::status(json);
	if (paths)
	{
		if (json) std::puts(R"({"app":"arccompanion","paths":[]})");
		return 0;
	}
	std::fputs("arccompanion: expected launch -- COMMAND [ARGS]...\n", stderr);
	return 2;
}
