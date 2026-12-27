module;

#include <args.hxx>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.commands;
import retinue.inspect.commands;
import retinue.inspect.scripts.coverage;
import retinue.inspect.scripts.evidence;
import retinue.inspect.scripts.review;
import retinue.inspect.scripts.inference;
import retinue.inspect.scripts.decompiler;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.scripts.output;
import retinue.inspect.scripts.snapshots;
import retinue.warframe.resources;
import retinue.warframe.process;
import retinue.warframe.scripts;

namespace retinue::inspect
{
	namespace script
	{
		using namespace warframe::scripts;
		Status list_profiles(std::string_view key)
		{
			Record out;
			out.root = yyjson_mut_arr(out.doc);
			for (auto bytes : profiles())
			{
				auto p = profile(bytes);
				if (!p) return std::unexpected(p.error());
				auto doc = files::json(bytes);
				auto* data = yyjson_doc_get_root(doc.get());
				if (!key.empty())
				{
					if (p->id != key && p->executable != key) continue;
					out.root = yyjson_val_mut_copy(out.doc, data);
					if (!yyjson_mut_obj_get(out.root, "symbols")) yyjson_mut_obj_add_obj(out.doc, out.root, "symbols");
					return out.print();
				}
				auto* value = yyjson_mut_arr_add_obj(out.doc, out.root);
				for (auto field : {"id", "executable_sha256", "status"})
					yyjson_mut_obj_add_val(
						out.doc, value, field, yyjson_val_mut_copy(out.doc, yyjson_obj_get(data, field)));
				yyjson_mut_obj_add_uint(
					out.doc, value, "mapped_opcodes", yyjson_arr_size(yyjson_obj_get(data, "mapping")));
			}
			if (!key.empty()) return fail(Errc::invalid, "unknown script profile");
			return out.print();
		}

		Status list_features()
		{
			auto doc = files::json(features());
			Record out;
			out.root = yyjson_val_mut_copy(out.doc, yyjson_doc_get_root(doc.get()));
			auto it = yyjson_mut_obj_iter_with(yyjson_mut_obj_get(out.root, "features"));
			while (auto* key = yyjson_mut_obj_iter_next(&it))
			{
				auto* entry = yyjson_mut_obj_iter_get_val(key);
				for (auto field : {"scripts", "native", "properties", "data", "depends_on"})
					if (!yyjson_mut_obj_get(entry, field)) yyjson_mut_obj_add_arr(out.doc, entry, field);
			}
			return out.print();
		}

		struct Input
		{
			args::Command command;
			String file{command, "input", "Bytecode file, or - for stdin"};
			args::NargsValueFlag<std::string> cache{
				command, "source", "Directory, package, resource", {"cache"}, 3, {}, Options::Single};
			args::NargsValueFlag<std::string> stored{
				command, "snapshot", "Workspace, name, resource", {"snapshot"}, 3, {}, Options::Single};
			Option adapter{command, "adapter", "Profile ID or executable SHA-256", {"adapter"}, Options::Single};
			Option external{command, "profile", "External profile", {"profile"}, Options::Single};

			Input(Branch& group, std::string name, std::string help) : command(group, std::move(name), std::move(help))
			{
			}

			Result<std::string> load(Record& record, std::optional<Profile>& prior)
			{
				auto* source = yyjson_mut_obj_add_obj(record.doc, record.root, "source");
				auto field = [&](char const* name, std::string const& text)
				{
					yyjson_mut_obj_add_strcpy(record.doc, source, name, text.c_str());
				};
				if (stored)
				{
					auto& words = stored.Get();
					auto snap = Snapshot::open(words[0], words[1]);
					if (!snap) return std::unexpected(snap.error());
					prior = std::move(snap->dialect);
					field("kind", "snapshot");
					field("workspace", words[0]);
					field("name", words[1]);
					field("resource", words[2]);
					return snap->read(words[2]);
				}
				if (cache)
				{
					auto& words = cache.Get();
					if (words[2].empty()) return fail(Errc::invalid, "missing script path");
					auto package = warframe::Package::open(words[0], words[1], {'B', words[2], {}});
					if (!package) return std::unexpected(package.error());
					if (package->entries().size() != 1) return fail(Errc::invalid, "missing script resource");
					auto& item = package->entries().front();
					field("kind", "cache");
					field("directory", words[0]);
					field("package", words[1]);
					field("path", item.path);
					field("split", "B");
					warframe::Decoder decoder;
					return package->read(item, decoder, max_bytes);
				}
				if (*file == "-")
				{
					field("kind", "stdin");
					return files::read(STDIN_FILENO, max_bytes);
				}
				field("kind", "file");
				field("path", *file);
				return files::read(*file, max_bytes);
			}

			Result<Profile> dialect(std::optional<Profile> prior)
			{
				if (external)
				{
					auto data = files::read(*external, 4 << 20);
					if (!data) return std::unexpected(data.error());
					auto p = profile(*data);
					if (p && prior && p->executable != prior->executable)
						return fail(Errc::invalid, "profile executable mismatch");
					return p;
				}
				if (prior) return std::move(*prior);
				if (adapter) return builtin(*adapter);
				auto image = warframe::current_executable();
				if (!image) return std::unexpected(image.error());
				return builtin(image->sha256);
			}

			Status run()
			{
				Record out;
				std::optional<Profile> prior;
				auto bytes = load(out, prior);
				if (!bytes) return std::unexpected(bytes.error());
				if (command.Name() == "read") return files::output(*bytes);
				auto p = dialect(std::move(prior));
				if (!p) return std::unexpected(p.error());
				auto chunk = parse(std::move(*bytes), *p);
				if (!chunk) return std::unexpected(chunk.error());
				if (command.Name() == "info") return info(out, *p, *chunk);
				if (!chunk->complete())
				{
					for (std::size_t i = 0; i < chunk->functions.size(); ++i)
					{
						auto& fn = chunk->functions[i];
						if (!fn.uncertain) continue;
						auto pc = *fn.uncertain;
						std::fprintf(stderr, "prototype %zu at pc %zu: opcode 0x%02x\n", i, pc, fn.word(pc) & 255);
						break;
					}
					return fail(Errc::decode, "unmapped opcode or missing AUX word");
				}
				if (command.Name() == "disassemble") return disassemble(*p, *chunk);
				auto normalized = normalize(*chunk, *p);
				if (!normalized) return std::unexpected(normalized.error());
				if (command.Name() == "normalize") return files::output(*normalized);
				auto text = decompile(*normalized, *p, *chunk);
				if (!text) return std::unexpected(text.error());
				return files::output(*text);
			}
		};

		struct Named
		{
			args::Command command;
			String root{command, "workspace", "Snapshot workspace", Options::Required};
			String name{command, "name", "Snapshot name", Options::Required};
			Named(Branch& group, std::string name, std::string help) : command(group, std::move(name), std::move(help))
			{
			}
		};

		struct Pair : Named
		{
			String after{command, "after", "Target snapshot", Options::Required};
			Option override_profile{command, "profile", "Override target profile", {"profile"}, Options::Single};
			using Named::Named;
		};
	} // namespace script

	export struct Scripts
	{
		Branch group;
		args::Command profiles{group, "profiles", "List or export script profiles."};
		String key{profiles, "id", "Profile ID or executable SHA-256"};
		args::Command features{group, "features", "Export the feature dependency manifest."};
		script::Input read{group, "read", "Write original bytecode."};
		script::Input info{group, "info", "Inspect prototypes and constants."};
		script::Input normalize{group, "normalize", "Write canonical bytecode."};
		script::Input disassemble{group, "disassemble", "Disassemble mapped instructions."};
		script::Input decompile{group, "decompile", "Reconstruct source with wf-luau-decompiler."};
		args::Command snapshots{group, "snapshots", "List retained snapshots."};
		String directory{snapshots, "workspace", "Snapshot workspace", Options::Required};
		script::Named show{group, "show", "Show a script manifest."};
		Option filter{show.command, "path", "Filter by resource path", {"path"}, Options::Single};
		script::Named coverage{group, "coverage", "Count known instructions and atom locations."};
		Option coverage_profile{coverage.command, "profile", "Test an updated profile", {"profile"}, Options::Single};
		script::Pair infer{group, "infer", "Find candidate mappings from matching bodies."};
		Option output{infer.command, "output", "Create candidate profile", {"output-profile"}, Options::Single};
		script::Pair compare{group, "compare", "Compare script snapshots and their feature dependencies."};
		Option dependencies{compare.command, "features", "Feature manifest", {"features"}, Options::Single};
		args::Flag check{compare.command, "check", "Fail when review is required", {"check"}};
		script::Named evidence{group, "evidence", "Attach supporting property and native evidence."};
		String bindings{evidence.command, "bindings", "Evidence binding manifest", Options::Required};
		script::Named ingest{group, "import", "Import a manifest with profile and script paths."};
		String manifest{ingest.command, "manifest", "JSON manifest", Options::Required};
		script::Named snapshot{group, "snapshot", "Retain script bytecode from installed packages."};
		Option exe{
			snapshot.command, "executable", "Warframe executable", {"executable"}, Options::Single | Options::Required};
		Option cache{snapshot.command, "cache", "Cache.Windows directory", {"cache"}, Options::Single};
		Option profile{snapshot.command, "profile", "External profile", {"profile"}, Options::Single};
		args::ValueFlagList<std::string> packages{
			snapshot.command, "package", "Limit to one or more packages", {"package"}};
		Option path{snapshot.command, "path", "Filter by resource path", {"path"}, Options::Single};

		explicit Scripts(Branch& parent) : group(parent, "script", "Inspect and retain Warframe scripts.") {}

		int execute()
		{
			if (profiles) return finish(script::list_profiles(*key));
			if (features) return finish(script::list_features());
			if (snapshots) return finish(script::snapshots(*directory));
			if (show.command || coverage.command || infer.command || compare.command || evidence.command)
			{
				auto& pair = infer.command ? infer : compare;
				script::Named& cmd = show.command     ? show :
				                     coverage.command ? coverage :
				                     evidence.command ? evidence :
				                                        pair;
				auto snap = script::Snapshot::open(*cmd.root, *cmd.name);
				if (!snap) return finish(std::unexpected(snap.error()));
				if (show.command) return finish(snap->show(*filter));
				if (evidence.command) return finish(script::bind(*snap, *bindings));
				if (coverage.command)
				{
					if (coverage_profile)
					{
						if (auto status = snap->override_profile(*coverage_profile); !status) return finish(status);
					}
					return finish(script::coverage(*snap));
				}
				auto next = script::Snapshot::open(*cmd.root, *pair.after);
				if (!next) return finish(std::unexpected(next.error()));
				if (pair.override_profile)
				{
					if (auto status = next->override_profile(*pair.override_profile); !status) return finish(status);
				}
				if (compare.command) return finish(script::compare(*snap, *next, *dependencies, bool(check)));
				return finish(script::infer(*snap, *next, *output));
			}
			if (snapshot.command || ingest.command)
			{
				auto& cmd = snapshot.command ? snapshot : ingest;
				script::CaptureOptions opts;
				opts.root = *cmd.root;
				opts.name = *cmd.name;
				if (ingest.command) opts.manifest = *manifest;
				else
				{
					opts.executable = *exe;
					opts.directory = *cache;
					opts.profile_file = *profile;
					opts.packages = packages.Get();
					if (path) opts.filter = *path;
				}
				return finish(script::capture(std::move(opts)));
			}
			for (auto* cmd : {&read, &info, &normalize, &disassemble, &decompile})
			{
				if (!cmd->command) continue;
				if (int(bool(cmd->cache)) + int(bool(cmd->stored)) + int(bool(cmd->file)) != 1)
					return usage("select exactly one file, --cache or --snapshot");
				if (cmd->adapter && (cmd->external || cmd->stored))
					return usage("--adapter conflicts with --profile and --snapshot");
				return finish(cmd->run());
			}
			return usage("missing script command");
		}
	};
} // namespace retinue::inspect
