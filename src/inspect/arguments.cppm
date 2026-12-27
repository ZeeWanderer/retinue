module;

#include <args.hxx>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

export module retinue.inspect.arguments;
export import retinue.inspect.commands;
export import retinue.inspect.memory.ranges;
export import retinue.inspect.memory.journal;

export namespace retinue::inspect
{
	bool interval(std::string_view start, std::string_view length, memory::Range& r)
	{
		session::Address n;
		if (!address(start, r.start) || !address(length, n) || !n || n > UINT64_MAX - r.start) return false;
		r.end = r.start + n;
		return true;
	}

	struct SelectionArgs
	{
		args::Command& parent;
		Option scope{parent, "scope", "research, heap, image or readable", {"scope"}, "research", Options::Single};
		args::ValueFlagList<std::string> ranges{parent, "range", "START:LENGTH, repeatable", {"range"}};

		void attach(args::Command& command)
		{
			command.Add(scope);
			command.Add(ranges);
		}

		Status parse(memory::Selection& out)
		{
			if (*scope != "research" && *scope != "heap" && *scope != "image" && *scope != "readable")
				return fail(Errc::invalid, "unknown memory scope");
			out.scope = *scope;
			for (auto const& arg : ranges.Get())
			{
				std::string_view text(arg);
				auto separator = text.find(':');
				if (separator == text.npos ||
					!interval(text.substr(0, separator), text.substr(separator + 1), out.ranges.emplace_back()))
					return fail(Errc::invalid, "expected range START:LENGTH");
			}
			return {};
		}
	};

	struct RecordingArgs
	{
		args::Command& watch;
		String output{watch, "output", "New recording file", Options::Required};
		Option duration{watch, "seconds", "Recording duration", {"seconds"}, "30", Options::Single};
		Option period{watch, "ms", "Polling interval", {"interval-ms"}, "50", Options::Single};
		Option capacity{watch, "bytes", "Recording size limit", {"record-bytes"}, "67108864", Options::Single};

		bool parse(journal::Options& timing)
		{
			using namespace std::chrono;
			unsigned ms{};
			double seconds{};
			if (output->empty() || !number(*duration, seconds) || !std::isfinite(seconds) || seconds < .000001 ||
				seconds > 1800 || !number(*period, ms) || ms < 10 || ms > 5000 || !number(*capacity, timing.limit) ||
				timing.limit < 65536 || timing.limit > 1u << 30)
				return false;
			timing.duration = round<microseconds>(std::chrono::duration<double>(seconds));
			timing.interval = milliseconds(ms);
			return true;
		}
	};
} // namespace retinue::inspect
