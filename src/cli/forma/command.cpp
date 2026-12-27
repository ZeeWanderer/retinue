module;
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

module retinue.cli.forma;
import retinue.cli.terminal;
import retinue.tools.output;
import retinue.tools.builds;
import retinue.files;
import retinue.tool;

namespace retinue::cli::forma
{
	namespace
	{
		using namespace std::chrono_literals;
		namespace fs = std::filesystem;

		int error(std::string_view message)
		{
			std::fprintf(stderr, "error: %.*s\n", int(message.size()), message.data());
			return 1;
		}

		bool conflict(fs::path const& output, std::string const& input)
		{
			std::error_code ec;
			return input != "-" && (output == input || fs::equivalent(output, input, ec));
		}

		std::string destination(std::string const& input, bool source, bool svg)
		{
			auto name = fs::path(input).replace_extension().string();
			std::string suffix = source ? ".config" : ".plan";
			if (!name.ends_with(suffix)) name += suffix;
			return name + (svg ? ".svg" : ".html");
		}

		bool show(std::vector<Sheet> const& sheets, std::string const& path, bool svg, bool open)
		{
			if (!files::publish(path, render(sheets, svg))) return false;
			if (!open) return true;
			std::error_code ec;
			auto file = fs::absolute(path, ec).string();
			if (ec) return false;
			char tool[] = "/usr/bin/xdg-open";
			char* args[] = {tool, file.data(), nullptr};
			auto status = session::run_tool(args, 10s);
			return status && *status == 0;
		}

		Parsed<PlanBuild> request(Options const& options, std::string const& path)
		{
			if (options.saved && options.stamp) return PlanBuild{ReadPlan{*options.saved, options.stamp}};
			if (options.saved) return PlanBuild{*options.saved};
			FormaLoadout loadout;
			if (options.configs.empty())
			{
				auto data = path == "-" ? files::read(STDIN_FILENO, max_frame) : files::read(path, max_frame);
				if (!data) return std::unexpected(std::string(data.error().operation));
				auto value = loadout_document(*data);
				if (!value) return std::unexpected(std::string(value.error().operation));
				loadout = std::get<FormaLoadout>(std::move(value->input));
			}
			else
			{
				auto read = configuration(path);
				if (!read) return std::unexpected(read.error());
				loadout = std::move(*read);
			}
			if (options.budget) loadout.max_cost = options.budget;
			loadout.allow_omni |= options.omni;
			loadout.allow_umbral |= options.umbral;
			loadout.prefer_omni |= options.prefer;
			return PlanBuild{std::move(loadout)};
		}

		// Each solved result is independently readable JSON (a YAML 1.2 document).
		// Keep the same keys as the CLI and MCP, not another solver serialization.
		Parsed<std::string> serialize(std::vector<Sheet> const& sheets)
		{
			std::string bytes;
			for (auto& sheet : sheets)
			{
				json::Document doc;
				json::Object row{doc, doc.root};
				row.text("config", sheet.origin);
				tools::write(row, sheet.data);
				std::unique_ptr<char, decltype(&std::free)> text(
					yyjson_mut_val_write(doc.root, YYJSON_WRITE_PRETTY_TWO_SPACES, nullptr), std::free);
				if (!text) return std::unexpected("could not encode Forma plan");
				if (!bytes.empty()) bytes += "---\n";
				bytes += text.get();
				bytes += '\n';
				if (bytes.size() > 4 * 1024 * 1024) return std::unexpected("plan file too large; split the batch");
			}
			return bytes;
		}

		int emit(json::Document const& doc)
		{
			auto encoded = doc.encode();
			return !encoded || std::puts(encoded->c_str()) < 0 || std::fflush(stdout);
		}
	} // namespace

	int visualize(std::string const& path, std::string output, bool machine, bool svg, bool open)
	{
		auto parsed = documents(path);
		if (!parsed) return error(path + ": " + parsed.error());
		if (output.empty()) output = destination(path, parsed->front().source, svg);
		if (conflict(output, path)) return error("report destination is the input");
		if (!show(*parsed, output, svg, open)) return error("cannot write or open " + output);
		if (!machine) return std::puts(output.c_str()) < 0;
		json::Document doc;
		json::Object row{doc, doc.root};
		row.text("report", output);
		row.number("documents", parsed->size());
		return emit(doc);
	}

	int plan(std::string const& socket, bool machine, Options options)
	{
		bool batch = !options.configs.empty();
		if (unsigned(batch) + unsigned(!options.file.empty()) + unsigned(options.saved.has_value()) != 1)
			return error("use --config FILE, a JSON loadout, or --group ID --revision N");
		if (options.saved && (options.budget || options.omni || options.umbral || options.prefer))
			return error("edit the saved group's constraints before planning its revision");
		if (options.configs.size() > 32) return error("at most 32 configurations per batch");
		auto paths = options.configs;
		if (!batch) paths.push_back(options.saved ? "" : options.file);
		auto& output = options.output;
		if (batch && output.empty())
		{
			output = fs::path(paths.front()).replace_extension().string();
			output += output.ends_with(".plan") ? ".yml" : ".plan.yml";
		}
		std::string report;
		if (options.visualize)
		{
			auto source = output.empty() ? paths.front() : output;
			if (source.empty() || source == "-") source = "forma";
			report = destination(source, false, options.svg);
			if (!output.empty() && conflict(report, output)) return error("report would replace the saved plan");
		}
		for (auto& path : paths)
			if (!path.empty() &&
				((!output.empty() && conflict(output, path)) || (!report.empty() && conflict(report, path))))
				return error("output would replace an input file");

		bool failed = false;
		bool received = false;
		json::Document doc;
		json::Object root{doc, doc.root};
		auto* results = batch && machine ? root.array("results") : nullptr;
		std::vector<Sheet> solved;
		for (auto& path : paths)
		{
			auto op = request(options, path);
			if (!op)
			{
				error(path + ": " + op.error());
				failed = true;
				continue;
			}
			auto value = tools::read<FormaPlan>(socket, std::move(*op), tools::Clock::now() + 35s);
			if (!value)
			{
				error(value.error().operation);
				failed = true;
				continue;
			}
			received = true;
			if (machine)
			{
				auto row = batch ? root.add(results) : root;
				if (batch) row.text("config", path);
				tools::write(row, *value);
			}
			else
			{
				if (batch) std::printf("%s:\n", path.c_str());
				print(*value);
			}
			if (!value->builds.empty()) solved.emplace_back(path, std::move(*value));
			else if (batch || !output.empty() || options.visualize) failed = true;
		}
		if (!solved.empty() && !output.empty())
		{
			auto encoded = serialize(solved);
			if (!encoded) return error(encoded.error());
			if (!files::publish(output, *encoded)) return error("cannot write " + output);
			if (machine) root.text("output", output);
			else std::printf("Plan: %s\n", output.c_str());
		}
		if (!solved.empty() && !report.empty())
		{
			if (!show(solved, report, options.svg, options.open)) return error("cannot write or open " + report);
			if (machine) root.text("report", report);
			else std::printf("Report: %s\n", report.c_str());
		}
		if (machine && (batch || received) && emit(doc)) return 1;
		return failed;
	}
} // namespace retinue::cli::forma
