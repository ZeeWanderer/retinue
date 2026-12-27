module;

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fcntl.h>
#include <map>
#include <memory>
#include <optional>
#include <picosha2.h>
#include <set>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.snapshots;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.game;
import retinue.warframe.resources;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	namespace fs = std::filesystem;
	using namespace warframe::scripts;
	namespace
	{
		constexpr std::size_t max_manifest = 128 << 20;

		bool valid_name(std::string_view name)
		{
			return !name.empty() && name != "." && name != ".." &&
			       name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
			           name.npos;
		}

		Result<files::Json> read_json(fs::path const& path)
		{
			auto data = files::read(path, max_manifest);
			if (!data) return std::unexpected(data.error());
			auto result = files::json(*data);
			if (!result) return fail(Errc::decode, "invalid script manifest");
			return result;
		}

		Result<Profile> read_profile(yyjson_val* manifest)
		{
			auto bytes = files::write(yyjson_obj_get(manifest, "profile"));
			if (!bytes) return fail(Errc::decode, "missing script profile");
			return profile(bytes.get());
		}

		std::string hash(std::string_view data)
		{
			return picosha2::hash256_hex_string(data.begin(), data.end());
		}

		yyjson_mut_val* summary(Record& out, yyjson_val* snapshot)
		{
			auto* value = yyjson_mut_obj(out.doc);
			auto* profile = yyjson_obj_get(snapshot, "profile");
			auto* scripts = yyjson_obj_get(snapshot, "scripts");
			auto copy = [&](char const* name, yyjson_val* field)
			{
				yyjson_mut_obj_add_val(out.doc, value, name, yyjson_val_mut_copy(out.doc, field));
			};
			copy("name", yyjson_obj_get(snapshot, "name"));
			copy("source", yyjson_obj_get(snapshot, "source"));
			copy("profile_status", yyjson_obj_get(profile, "status"));
			copy("executable_sha256", yyjson_obj_get(profile, "executable_sha256"));
			copy("extraction_errors", yyjson_obj_get(snapshot, "errors"));
			yyjson_mut_obj_add_uint(out.doc, value, "scripts", yyjson_obj_size(scripts));
			std::size_t i, count, undecoded = 0;
			yyjson_val *key, *item;
			yyjson_obj_foreach(scripts, i, count, key, item)
			{
				if (yyjson_is_str(yyjson_obj_get(item, "decode_error")) ||
					yyjson_obj_size(yyjson_obj_get(item, "unmapped")))
					++undecoded;
			}
			yyjson_mut_obj_add_uint(out.doc, value, "undecoded", undecoded);
			return value;
		}
	} // namespace

	export struct Snapshot
	{
		fs::path root;
		files::Json document;
		Profile dialect;
		std::map<std::string_view, yyjson_val*> entries;

		static Result<Snapshot> open(fs::path const& dir, std::string const& name)
		{
			if (!valid_name(name)) return fail(Errc::invalid, "invalid snapshot name");
			auto doc = read_json(dir / "snapshots" / (name + ".json"));
			if (!doc) return std::unexpected(doc.error());
			auto* value = yyjson_doc_get_root(doc->get());
			if (yyjson_get_uint(yyjson_obj_get(value, "schema")) != 1 ||
				files::string(yyjson_obj_get(value, "name")) != name ||
				!yyjson_is_str(yyjson_obj_get(value, "source")) || !yyjson_is_obj(yyjson_obj_get(value, "scripts")) ||
				!yyjson_is_obj(yyjson_obj_get(value, "errors")))
				return fail(Errc::decode, "invalid script snapshot");
			auto dialect = read_profile(value);
			if (!dialect) return std::unexpected(dialect.error());
			Snapshot result{dir, std::move(*doc), std::move(*dialect), {}};
			auto it = yyjson_obj_iter_with(yyjson_obj_get(value, "scripts"));
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				auto name = files::string(key);
				auto* entry = yyjson_obj_iter_get_val(key);
				if (name.empty() || name.contains('\0') || !yyjson_is_obj(entry) ||
					!result.entries.emplace(name, entry).second)
					return fail(Errc::decode, "invalid or duplicate script record");
			}
			return result;
		}

		yyjson_val* manifest() const
		{
			return yyjson_doc_get_root(document.get());
		}
		char const* name() const
		{
			return yyjson_get_str(yyjson_obj_get(manifest(), "name"));
		}

		Status override_profile(std::string const& filename)
		{
			auto bytes = files::read(filename, 4 << 20);
			if (!bytes) return std::unexpected(bytes.error());
			auto p = profile(*bytes);
			if (!p) return std::unexpected(p.error());
			if (p->executable != dialect.executable) return fail(Errc::invalid, "profile executable mismatch");
			dialect = std::move(*p);
			return {};
		}

		Result<Chunk> decode(std::string_view path) const
		{
			auto bytes = read(path);
			if (!bytes) return std::unexpected(bytes.error());
			return parse(std::move(*bytes), dialect);
		}

		Result<std::string> read(std::string_view path) const
		{
			auto it = entries.find(path);
			if (it == entries.end()) return fail(Errc::invalid, "script not captured");
			auto* item = it->second;
			auto digest = files::string(yyjson_obj_get(item, "sha256"));
			auto* size = yyjson_obj_get(item, "bytes");
			if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos ||
				!yyjson_is_uint(size))
				return fail(Errc::decode, "invalid script blob reference");
			auto data = files::read(root / "blobs" / digest, max_bytes);
			if (!data) return data;
			if (data->size() != yyjson_get_uint(size) || hash(*data) != digest)
				return fail(Errc::decode, "corrupt script blob");
			return data;
		}

		Status show(std::string_view filter) const
		{
			Record out;
			out.root = yyjson_val_mut_copy(out.doc, manifest());
			auto iter = yyjson_mut_obj_iter_with(yyjson_mut_obj_get(out.root, "scripts"));
			while (auto* key = yyjson_mut_obj_iter_next(&iter))
			{
				if (!std::string_view(yyjson_mut_get_str(key)).contains(filter)) yyjson_mut_obj_iter_remove(&iter);
			}
			return out.print();
		}
	};

	export Status snapshots(fs::path const& dir)
	{
		std::error_code ec;
		std::set<std::string> names;
		for (fs::directory_iterator it(dir / "snapshots", ec), end; !ec && it != end; it.increment(ec))
			if (it->path().extension() == ".json") names.insert(it->path().stem().native());
		if (ec) return fail(Errc::io, "list script snapshots", ec.value());
		Record out;
		out.root = yyjson_mut_arr(out.doc);
		for (auto& name : names)
		{
			auto snap = Snapshot::open(dir, name);
			if (!snap) return std::unexpected(snap.error());
			yyjson_mut_arr_append(out.root, summary(out, snap->manifest()));
		}
		return out.print();
	}

	// Publish a complete file without replacing another capture. link() also
	// handles two writers racing on the same name outside the workspace lock.
	export Status publish(fs::path const& file, std::string_view bytes)
	{
		auto temporary = (file.parent_path() / ".writing-XXXXXX").string();
		session::Fd fd(::mkostemp(temporary.data(), O_CLOEXEC));
		if (fd.get() < 0 && errno == ENOENT && file.has_parent_path())
		{
			std::error_code ec;
			fs::create_directories(file.parent_path(), ec);
			if (ec) return fail(Errc::io, "create output directory", ec.value());
			temporary = (file.parent_path() / ".writing-XXXXXX").string();
			fd = session::Fd(::mkostemp(temporary.data(), O_CLOEXEC));
		}
		if (fd.get() < 0) return fail(Errc::io, "create snapshot file", errno);
		auto result = files::output(bytes, fd.get());
		if (result && (::fsync(fd.get()) || ::link(temporary.c_str(), file.c_str())))
			result = fail(Errc::io, "publish snapshot file", errno);
		::unlink(temporary.c_str());
		return result;
	}

	namespace
	{
		struct Capture
		{
			fs::path root;
			Record out;
			Profile dialect;
			std::map<std::string, yyjson_mut_val*> records;
			std::map<std::string, std::string> errors;

			Status retain(std::string bytes, std::string const& path)
			{
				if (records.contains(path)) return fail(Errc::invalid, "duplicate script path across packages");
				auto digest = hash(bytes);
				auto file = root / "blobs" / digest;
				std::error_code ec;
				if (fs::exists(file, ec))
				{
					auto stored = files::read(file, max_bytes);
					if (!stored || *stored != bytes) return fail(Errc::decode, "corrupt stored blob");
				}
				else if (auto status = publish(file, bytes); !status) return status;
				auto* doc = out.doc;
				auto* entry = yyjson_mut_obj(doc);
				yyjson_mut_obj_add_strcpy(doc, entry, "sha256", digest.c_str());
				yyjson_mut_obj_add_uint(doc, entry, "bytes", bytes.size());
				auto* unknown = yyjson_mut_obj_add_obj(doc, entry, "unmapped");
				auto parsed = parse(std::move(bytes), dialect);
				if (!parsed)
				{
					yyjson_mut_obj_add_str(doc, entry, "decode_error", parsed.error().operation.data());
				}
				else
				{
					yyjson_mut_obj_add_null(doc, entry, "decode_error");
					std::map<unsigned, unsigned> unmapped;
					for (auto& fn : parsed->functions)
						if (fn.uncertain) ++unmapped[std::uint8_t(fn.word(*fn.uncertain))];
					for (auto [op, n] : unmapped)
						yyjson_mut_obj_add(
							unknown, yyjson_mut_strcpy(doc, std::to_string(op).c_str()), yyjson_mut_uint(doc, n));
				}
				records.emplace(path, entry);
				return {};
			}

			void add(std::string const& path, Result<std::string> bytes)
			{
				if (!bytes) errors[path] = bytes.error().operation;
				else if (auto status = retain(std::move(*bytes), path); !status)
					errors[path] = status.error().operation;
			}

			Status finish(fs::path const& target)
			{
				auto* scripts = yyjson_mut_obj_add_obj(out.doc, out.root, "scripts");
				for (auto& [path, item] : records) yyjson_mut_obj_add_val(out.doc, scripts, path.c_str(), item);
				auto* failures = yyjson_mut_obj_add_obj(out.doc, out.root, "errors");
				for (auto& [path, error] : errors)
					yyjson_mut_obj_add_str(out.doc, failures, path.c_str(), error.c_str());
				files::JsonText data(yyjson_mut_val_write(out.root, YYJSON_WRITE_PRETTY, nullptr), std::free);
				if (!data || std::string_view(data.get()).size() > max_manifest)
					return fail(Errc::invalid, "invalid or oversized script manifest");
				if (auto status = publish(target, data.get()); !status) return status;
				auto doc = files::json(data.get());
				Record result;
				result.root = summary(result, yyjson_doc_get_root(doc.get()));
				if (auto status = result.print(); !status) return status;
				if (!errors.empty()) return fail(Errc::decode, "snapshot retained with extraction errors");
				return {};
			}
		};

	} // namespace

	export Result<std::string> file_hash(fs::path const& path)
	{
		auto id = session::fingerprint(path);
		if (!id) return std::unexpected(id.error());
		return std::move(id->sha256);
	}

	namespace
	{
		using Stamp = std::map<fs::path, std::pair<std::uintmax_t, fs::file_time_type>>;
		Result<Stamp> stamp(fs::path const& directory)
		{
			std::error_code ec;
			Stamp entries;
			for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
			{
				if (!it->is_regular_file(ec)) continue;
				auto size = it->file_size(ec);
				if (ec) break;
				entries.emplace(it->path(), std::pair{size, it->last_write_time(ec)});
			}
			if (ec) return fail(Errc::io, "read cache timestamp", ec.value());
			return entries;
		}

		Status from_manifest(Capture& capture, fs::path const& source)
		{
			auto doc = read_json(source);
			if (!doc) return std::unexpected(doc.error());
			auto* root = yyjson_doc_get_root(doc->get());
			auto p = read_profile(root);
			if (!p) return std::unexpected(p.error());
			capture.dialect = std::move(*p);
			auto& out = capture.out;
			out.put("profile", yyjson_val_mut_copy(out.doc, yyjson_obj_get(root, "profile")));
			out.put("source", yyjson_mut_strcpy(out.doc, ("import:" + source.string()).c_str()));
			out.put("packages", yyjson_mut_arr(out.doc));
			out.put("path_filter", yyjson_mut_null(out.doc));
			auto* items = yyjson_obj_get(root, "scripts");
			if (!yyjson_is_obj(items)) return fail(Errc::decode, "invalid script import");
			std::size_t i, count;
			yyjson_val *key, *value;
			yyjson_obj_foreach(items, i, count, key, value)
			{
				if (!yyjson_is_str(value) || files::string(key).contains('\0') || files::string(value).contains('\0'))
					return fail(Errc::decode, "invalid script path");
				capture.add(yyjson_get_str(key), files::read(source.parent_path() / yyjson_get_str(value), max_bytes));
			}
			return {};
		}
	} // namespace

	export struct CaptureOptions
	{
		fs::path root;
		std::string name;
		fs::path manifest, executable, profile_file;
		std::string directory;
		std::vector<std::string> packages;
		std::optional<std::string> filter;
	};

	namespace
	{
		Status from_cache(Capture& capture, CaptureOptions& opts)
		{
			using namespace warframe;
			if (opts.directory.empty())
			{
				auto dir = cache_directory();
				if (!dir) return std::unexpected(dir.error());
				opts.directory = std::move(*dir);
			}
			auto digest = file_hash(opts.executable);
			if (!digest) return std::unexpected(digest.error());
			auto& out = capture.out;
			yyjson_mut_val* mapping = nullptr;
			if (!opts.profile_file.empty())
			{
				auto doc = read_json(opts.profile_file);
				if (!doc) return std::unexpected(doc.error());
				mapping = yyjson_val_mut_copy(out.doc, yyjson_doc_get_root(doc->get()));
			}
			else
			{
				for (auto bytes : profiles())
				{
					auto doc = files::json(bytes);
					auto* value = yyjson_doc_get_root(doc.get());
					if (files::string(yyjson_obj_get(value, "executable_sha256")) == *digest)
						mapping = yyjson_val_mut_copy(out.doc, value);
				}
				if (!mapping)
				{
					mapping = yyjson_mut_obj(out.doc);
					yyjson_mut_obj_add_uint(out.doc, mapping, "schema", 1);
					yyjson_mut_obj_add_uint(out.doc, mapping, "bytecode_version", 9);
					yyjson_mut_obj_add_uint(out.doc, mapping, "type_version", 3);
					yyjson_mut_obj_add_uint(out.doc, mapping, "boolean_bytes", 4);
					yyjson_mut_obj_add_str(out.doc, mapping, "status", "unmapped");
					yyjson_mut_obj_add_strcpy(out.doc, mapping, "id", digest->substr(0, 12).c_str());
					yyjson_mut_obj_add_strcpy(out.doc, mapping, "executable_sha256", digest->c_str());
					yyjson_mut_obj_add_arr(out.doc, mapping, "mapping");
					yyjson_mut_obj_add_obj(out.doc, mapping, "symbols");
				}
			}
			files::JsonText data(yyjson_mut_val_write(mapping, 0, nullptr), std::free);
			if (!data) return fail(Errc::decode, "invalid capture profile");
			auto p = profile(data.get());
			if (!p) return std::unexpected(p.error());
			if (p->executable != *digest) return fail(Errc::invalid, "profile executable mismatch");
			capture.dialect = std::move(*p);
			out.put("profile", mapping);
			out.put("source", yyjson_mut_strcpy(out.doc, ("cache:" + opts.directory).c_str()));
			if (opts.packages.empty())
			{
				auto names = packages(opts.directory);
				if (!names) return std::unexpected(names.error());
				opts.packages.assign(names->begin(), names->end());
			}
			auto* list = yyjson_mut_obj_add_arr(out.doc, out.root, "packages");
			for (auto& name : opts.packages) yyjson_mut_arr_add_strcpy(out.doc, list, name.c_str());
			out.put("path_filter",
				opts.filter ? yyjson_mut_strcpy(out.doc, opts.filter->c_str()) : yyjson_mut_null(out.doc));
			auto before = stamp(opts.directory);
			if (!before) return std::unexpected(before.error());
			Decoder decoder;
			for (auto& name : opts.packages)
			{
				auto pkg = Package::open(opts.directory, name, {'B', {}, opts.filter.value_or("")});
				if (!pkg)
				{
					capture.errors["package:" + name] = pkg.error().operation;
					continue;
				}
				for (auto& item : pkg->entries())
				{
					if (!item.path.ends_with(".lua")) continue;
					capture.add(item.path, pkg->read(item, decoder, max_bytes));
				}
			}
			auto after = stamp(opts.directory);
			auto current = file_hash(opts.executable);
			if (!after || !current || *before != *after || *digest != *current)
				capture.errors["source"] = "game files changed during capture";
			return {};
		}
	} // namespace

	export Status capture(CaptureOptions opts)
	{
		if (!valid_name(opts.name)) return fail(Errc::invalid, "invalid snapshot name");
		std::error_code ec;
		for (auto folder : {"blobs", "snapshots"})
		{
			fs::create_directories(opts.root / folder, ec);
			if (ec) return fail(Errc::io, "create snapshot directory", ec.value());
		}
		session::Fd lock(::open((opts.root / ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600));
		if (lock.get() < 0 || ::flock(lock.get(), LOCK_EX | LOCK_NB))
			return fail(Errc::io, "script workspace is busy", errno);
		auto target = opts.root / "snapshots" / (opts.name + ".json");
		if (fs::exists(target, ec) || ec) return fail(Errc::io, "snapshot already exists or cannot be inspected");
		Capture state;
		state.root = opts.root;
		state.out.number("schema", 1);
		state.out.field("name", opts.name.c_str());
		state.out.field("extractor_version", RETINUE_VERSION);
		using namespace std::chrono;
		state.out.number(
			"captured_unix_ms", duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
		auto status = opts.manifest.empty() ? from_cache(state, opts) : from_manifest(state, opts.manifest);
		if (!status) return status;
		return state.finish(target);
	}
} // namespace retinue::inspect::script
