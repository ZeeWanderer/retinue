module;

#include <args.hxx>
#include <chrono>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

export module retinue.inspect.ui.commands;
import retinue.inspect.commands;
import retinue.inspect.ui.capture;
import retinue.inspect.ui.geometry;

namespace retinue::inspect
{
	export struct UiCommands
	{
		Branch group;
		args::Command state{group, "state", "Observe the current movie registry."};
		args::Command movies{group, "movies", "Discover movies from available memory."};
		args::Command objects{group, "objects", "Enumerate text objects."};
		args::Command relic{group, "relic", "Read relic selection and rewards."};
		args::Command replay{group, "replay", "Compare saved UI evidence with replayed reads."};
		args::Command find{group, "find", "Find UI text and references."};
		args::Command capture{group, "capture", "Retain UI evidence in a new directory."};
		args::Command tree{group, "tree", "Inspect projected display objects for matching movies."};
		args::Command ducats{group, "ducats", "Inspect the kiosk and hovered price."};
		Option pid{state, "pid", "Select a Warframe process", {"pid"}, Options::Single};
		Option input{state, "path", "Read a recording instead of a live session", {"capture"}, Options::Single};
		String filter{objects, "movie", "Movie path substring"};
		String movie{tree, "movie", "Movie path substring", Options::Required};
		Option save{
			tree, "directory", "Record exactly the display reads in a new directory", {"save"}, Options::Single};
		Option bytes{objects, "bytes", "Maximum bytes per text value", {"text-bytes"}, "1024", Options::Single};
		Option limit{objects, "objects", "Maximum objects per movie", {"limit"}, "2048", Options::Single};
		String directory{replay, "directory", "Recorded UI evidence", Options::Required};
		String output{capture, "directory", "New output directory", Options::Required};
		args::PositionalList<std::string> terms{find, "terms", "Text to locate"};

		explicit UiCommands(args::Command& parent) : group(parent, "ui", "Inspect Warframe interface state.")
		{
			capture.Add(terms);
			tree.Add(limit);
			ducats.Add(save);
			for (auto command : {&movies, &objects, &relic, &find, &capture, &tree, &ducats})
			{
				command->Add(pid);
				command->Add(input);
			}
		}
		int execute()
		{
			if (!state && !movies && !objects && !relic && !replay && !find && !capture && !tree && !ducats)
				return usage("expected a UI command");
			if (tree && movie->empty()) return usage("expected a movie path substring");
			if (save && save->empty()) return usage("expected a new output directory");
			if (find && terms.Get().empty()) return usage("expected at least one text term");
			if (capture && output->empty()) return usage("expected a new output directory");
			int process{};
			if (pid && input) return usage("--pid and --capture are mutually exclusive");
			if (pid && (!number(*pid, process) || process <= 0)) return usage("expected a positive PID");
			if ((replay && directory->empty()) || (input && input->empty())) return usage("empty capture path");
			unsigned length{}, count{};
			if (objects && (!number(*bytes, length) || !length || length > 4096)) return usage("invalid text limit");
			if ((objects || tree) && (!number(*limit, count) || !count || count > 10000))
				return usage("invalid object limit");
			auto selected = pid ? std::optional{process} : std::nullopt;
			auto source = memory::open(selected, replay ? *directory : *input,
				{std::chrono::seconds(capture ? 30 : 120), (movies || find || capture) ? (64ull << 30) : (256ull << 20),
					0},
				true);
			if (!source) return finish(std::unexpected(source.error()));
			if (tree || ducats) return finish(screens::geometry(*source, *movie, count, *save));
			if (capture) return finish(screens::retain(*source, *output, terms.Get()));
			if (find) return finish(screens::find(*source, terms.Get()));
			if (movies) return finish(screens::movies(*source));
			if (objects) return finish(screens::objects(*source, *filter, length, count));
			using screens::Report;
			return finish(screens::inspect(*source, replay ? Report::replay : relic ? Report::relics : Report::state));
		}
	};
} // namespace retinue::inspect
