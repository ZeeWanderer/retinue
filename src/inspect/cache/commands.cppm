module;

#include <algorithm>
#include <args.hxx>
#include <cctype>
#include <charconv>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

export module retinue.inspect.cache.commands;
import retinue.inspect.cache.reader;
import retinue.inspect.commands;

namespace retinue::inspect
{
	namespace cache_args
	{
		char split(std::string const& option)
		{
			if (option.size() != 1) return 0;
			auto c = char(std::toupper(static_cast<unsigned char>(option.front())));
			return std::string_view("HBF").contains(c) ? c : 0;
		}

		std::string hex(std::string input)
		{
			std::erase_if(input, [](char c) { return std::string_view(" :_-").contains(c); });
			std::string_view value(input);
			if (value.starts_with("0x") || value.starts_with("0X")) value.remove_prefix(2);
			if (value.size() % 2) return {};
			std::string out;
			out.reserve(value.size() / 2);
			while (!value.empty())
			{
				unsigned byte{};
				auto parsed = std::from_chars(value.data(), value.data() + 2, byte, 16);
				if (parsed.ec != std::errc{} || parsed.ptr != value.data() + 2) return {};
				out += char(byte);
				value.remove_prefix(2);
			}
			return out;
		}

		struct Source
		{
			args::Command command;
			String directory{command, "directory", "Cache.Windows", Options::Required};
			String package{command, "package", "Package name", Options::Required};

			Source(Branch& base, char const* name, char const* help) : command(base, name, help) {}
		};

		struct Search : Source
		{
			String pattern;
			Option part{command, "split", "H, B or F", {"split"}, Options::Single};
			Option path{command, "path", "Path substring", {"path"}, Options::Single};
			Option limit{command, "limit", "Maximum matches", {"limit"}, "10000", Options::Single};
			Option bytes{command, "bytes", "Maximum encoded and expanded size", {"max-resource-bytes"}, "67108864",
				Options::Single};
			args::Flag stream{command, "stream", "Emit NDJSON", {"stream"}};
			args::Flag keep{command, "continue", "Continue after a resource error", {"continue-on-error"}};

			Search(Branch& group, bool binary)
				: Source(group, binary ? "scan" : "find", binary ? "Search hexadecimal bytes." : "Find literal text."),
				  pattern(command, binary ? "hex" : "text", "Search bytes", Options::Required)
			{
			}
		};
	} // namespace cache_args

	export struct Resources
	{
		using Search = cache_args::Search;
		using Source = cache_args::Source;
		Branch group;
		args::Command decoder{group, "decoder", "Report decoder availability."};
		args::Command locate{group, "locate", "Find Cache.Windows."};
		args::Command packages{group, "packages", "List packages."};
		String directory{packages, "directory", "Defaults to the installed game"};
		Source paths{group, "paths", "List resource paths and sizes."};
		String substring{paths.command, "substring", "Filter by path"};
		Source read{group, "read", "Write one split to stdout."};
		String path{read.command, "resource", "Resource path", Options::Required};
		String part{read.command, "split", "H, B or F", "B"};
		Source extract{group, "extract", "Extract all available splits."};
		String resource{extract.command, "resource", "Resource path", Options::Required};
		String output{extract.command, "output", "Output prefix", Options::Required};
		Search find{group, false}, scan{group, true};

		explicit Resources(Branch& parent) : group(parent, "cache", "Inspect Warframe packages.") {}

		int execute()
		{
			using cache_args::hex;
			using cache_args::split;
			using Action = Cache::Action;
			Cache options;
			if (decoder) options.action = Action::decoder;
			else if (locate) options.action = Action::locate;
			else if (packages)
			{
				options.action = Action::packages;
				options.directory = *directory;
			}
			else
			{
				auto& search = find.command ? find : scan;
				Source& source = paths.command ? paths : read.command ? read : extract.command ? extract : search;
				if (!source.command) return usage("missing cache command");
				options.directory = *source.directory;
				options.package = *source.package;
				if (paths.command)
				{
					options.action = Action::paths;
					options.path = *substring;
				}
				else if (read.command)
				{
					options.action = Action::read;
					options.path = *path;
					options.split = split(*part);
					if (!options.split) return usage("split must be H, B or F");
				}
				else if (extract.command)
				{
					options.action = Action::extract;
					options.path = *resource;
					options.prefix = *output;
				}
				else
				{
					options.action = Action::search;
					options.needle = find.command ? *search.pattern : hex(*search.pattern);
					options.path = *search.path;
					options.keep_going = bool(search.keep);
					options.stream = bool(search.stream);
					if (search.part)
					{
						options.split = split(*search.part);
						if (!options.split) return usage("split must be H, B or F");
					}
					if (options.needle.empty()) return usage("invalid search pattern");
					if (!number(*search.limit, options.limit) || !options.limit ||
						!number(*search.bytes, options.resource_limit) || !options.resource_limit)
						return usage("invalid search limit");
				}
			}
			return finish(run(std::move(options)));
		}
	};
} // namespace retinue::inspect
