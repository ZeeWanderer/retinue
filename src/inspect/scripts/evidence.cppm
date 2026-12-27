module;

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <picosha2.h>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.scripts.evidence;
import retinue.inspect.archive;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.scripts.json;
import retinue.inspect.scripts.snapshots;
import retinue.result;

namespace retinue::inspect::script
{
	namespace fs = std::filesystem;
	namespace
	{
		fs::path location(Snapshot const& snapshot)
		{
			return snapshot.root / "evidence" / (std::string(snapshot.name()) + ".json");
		}

		bool path_value(yyjson_val* value)
		{
			auto s = files::string(value);
			return !s.empty() && !s.contains('\0');
		}

		bool sha(yyjson_val* value)
		{
			auto s = files::string(value);
			return s.size() == 64 && s.find_first_not_of("0123456789abcdefABCDEF") == s.npos;
		}

		bool same_build(yyjson_val* value, Snapshot const& snap)
		{
			return yyjson_get_uint(yyjson_obj_get(value, "schema")) == 1 &&
			       files::string(yyjson_obj_get(value, "executable_sha256")) == snap.dialect.executable;
		}

		struct Bindings
		{
			Record out;
			yyjson_mut_val* properties = yyjson_mut_obj_add_obj(out.doc, out.root, "properties");
			yyjson_mut_val* native = yyjson_mut_obj_add_obj(out.doc, out.root, "native");
			std::set<std::string> decoders;
			std::map<std::string, std::string> sources;
			std::string packages;

			Result<files::Json> source(fs::path const& path)
			{
				auto data = files::read(path, 256 << 20);
				if (!data) return std::unexpected(data.error());
				// Hash and parse the very same bytes, even if the file is replaced.
				auto hash = picosha2::hash256_hex_string(data->begin(), data->end());
				auto [it, inserted] = sources.emplace(path.native(), hash);
				if (!inserted && it->second != hash) return fail(Errc::decode, "evidence changed during import");
				auto doc = files::json(*data);
				if (!doc) return fail(Errc::decode, "invalid evidence JSON");
				return doc;
			}

			Status add_properties(fs::path const& path)
			{
				auto doc = source(path);
				if (!doc) return std::unexpected(doc.error());
				auto* root = yyjson_doc_get_root(doc->get());
				auto field = [&](char const* key)
				{
					return yyjson_obj_get(root, key);
				};
				if (yyjson_get_uint(field("version")) != 46 ||
					!yyjson_is_true(yyjson_obj_get(field("stats"), "aligned")) || packages.empty() ||
					files::string(field("packages_sha256")) != packages || !sha(field("decoder_sha256")) ||
					!string_list(field("duplicate_paths")) || !string_list(field("requested")) ||
					!yyjson_is_obj(field("types")))
					return fail(Errc::decode, "incompatible Packages property report");
				std::set<std::string_view> duplicates;
				auto dup = yyjson_arr_iter_with(field("duplicate_paths"));
				while (auto* value = yyjson_arr_iter_next(&dup)) duplicates.insert(files::string(value));
				auto requested = yyjson_arr_iter_with(field("requested"));
				while (auto* name = yyjson_arr_iter_next(&requested))
					if (!yyjson_obj_get(field("types"), yyjson_get_str(name)))
						return fail(Errc::decode, "missing requested property");
				auto it = yyjson_obj_iter_with(field("types"));
				while (auto* key = yyjson_obj_iter_next(&it))
				{
					auto name = files::string(key);
					auto* value = yyjson_obj_iter_get_val(key);
					auto* body = yyjson_obj_get(value, "ownText");
					if (!name.starts_with('/') || name.contains('\0') || duplicates.contains(name) ||
						!yyjson_is_obj(value))
						return fail(Errc::decode, "invalid or ambiguous property");
					if (!yyjson_is_true(yyjson_obj_get(value, "missing")) &&
						(!yyjson_is_str(yyjson_obj_get(value, "parent")) ||
							!(yyjson_is_null(body) || yyjson_is_str(body))))
						return fail(Errc::decode, "incomplete property");
					auto* copy = ordered(out.doc, value);
					if (!copy) return fail(Errc::decode, "malformed property");
					if (auto* prior = yyjson_mut_obj_get(properties, name.data()))
					{
						if (!yyjson_mut_equals(prior, copy)) return fail(Errc::decode, "conflicting property evidence");
					}
					else yyjson_mut_obj_add(properties, yyjson_val_mut_copy(out.doc, key), copy);
				}
				decoders.emplace(files::string(field("decoder_sha256")));
				return {};
			}

			Status add_native(fs::path const& path, yyjson_val* key, std::size_t index, Snapshot const& snapshot)
			{
				auto doc = source(path);
				if (!doc) return std::unexpected(doc.error());
				auto query = report_query(yyjson_doc_get_root(doc->get()), snapshot.dialect.executable, index);
				if (!query) return std::unexpected(query.error());
				auto get = [&](char const* name)
				{
					return yyjson_obj_get(*query, name);
				};
				if (!yyjson_equals_str(get("kind"), "function") || !yyjson_is_true(get("found")) ||
					!yyjson_is_false(get("instructions_truncated")) || !yyjson_is_str(get("entry")) ||
					!yyjson_arr_size(get("instructions")))
					return fail(Errc::decode, "expected a complete function query");
				auto it = yyjson_arr_iter_with(get("instructions"));
				while (auto* op = yyjson_arr_iter_next(&it))
					if (!yyjson_is_str(yyjson_obj_get(op, "text")) || !yyjson_is_str(yyjson_obj_get(op, "address")))
						return fail(Errc::decode, "invalid function instruction");
				Record scratch;
				auto* body = ordered(scratch.doc, get("instructions"));
				if (!body) return fail(Errc::decode, "malformed instructions");
				auto digest = fingerprint(body);
				if (!digest) return std::unexpected(digest.error());
				auto* result = yyjson_mut_obj(out.doc);
				yyjson_mut_obj_add(native, yyjson_val_mut_copy(out.doc, key), result);
				yyjson_mut_obj_add_val(out.doc, result, "entry", yyjson_val_mut_copy(out.doc, get("entry")));
				yyjson_mut_obj_add_strcpy(out.doc, result, "sha256", digest->c_str());
				yyjson_mut_obj_add_uint(out.doc, result, "instructions", yyjson_arr_size(get("instructions")));
				return {};
			}

			Status finish(Snapshot const& snapshot)
			{
				if (sources.empty()) return fail(Errc::invalid, "no property or native reports");
				out.number("schema", 1);
				out.field("snapshot", snapshot.name());
				out.field("executable_sha256", snapshot.dialect.executable.c_str());
				auto* files = yyjson_mut_obj_add_obj(out.doc, out.root, "sources");
				for (auto& [path, digest] : sources)
					yyjson_mut_obj_add_str(out.doc, files, path.c_str(), digest.c_str());
				auto* list = yyjson_mut_obj_add_arr(out.doc, out.root, "decoders");
				for (auto& decoder : decoders) yyjson_mut_arr_add_str(out.doc, list, decoder.c_str());
				auto link_packages = [&](Record& r)
				{
					r.put("packages_sha256",
						packages.empty() ? yyjson_mut_null(r.doc) : yyjson_mut_str(r.doc, packages.c_str()));
				};
				link_packages(out);
				files::JsonText json(yyjson_mut_val_write(out.root, YYJSON_WRITE_PRETTY, nullptr), std::free);
				if (!json) return fail(Errc::decode, "serialize evidence");
				if (auto status = publish(location(snapshot), json.get()); !status) return status;
				Record summary;
				summary.field("snapshot", snapshot.name());
				summary.number("properties", yyjson_mut_obj_size(properties));
				summary.number("native", yyjson_mut_obj_size(native));
				link_packages(summary);
				return summary.print();
			}
		};
	} // namespace

	export Status bind(Snapshot const& snapshot, fs::path const& path)
	{
		auto bytes = files::read(path, 16 << 20);
		if (!bytes) return std::unexpected(bytes.error());
		auto doc = files::json(*bytes);
		auto* root = yyjson_doc_get_root(doc.get());
		if (!same_build(root, snapshot)) return fail(Errc::invalid, "evidence executable or schema mismatch");
		auto keys = yyjson_obj_iter_with(root);
		std::set<std::string_view> valid{"schema", "executable_sha256", "packages", "properties", "native"};
		while (auto* key = yyjson_obj_iter_next(&keys))
			if (!valid.erase(files::string(key))) return fail(Errc::invalid, "unknown or duplicate evidence field");
		auto base = path.parent_path();
		Bindings result;
		if (auto* pkg = yyjson_obj_get(root, "packages"); pkg && !yyjson_is_null(pkg))
		{
			if (!path_value(pkg)) return fail(Errc::invalid, "invalid Packages path");
			auto digest = file_hash(base / yyjson_get_str(pkg));
			if (!digest) return std::unexpected(digest.error());
			result.packages = std::move(*digest);
		}
		if (auto* props = yyjson_obj_get(root, "properties"))
		{
			if (!string_list(props)) return fail(Errc::decode, "invalid property reports");
			auto it = yyjson_arr_iter_with(props);
			while (auto* prop = yyjson_arr_iter_next(&it))
				if (auto status = result.add_properties(base / yyjson_get_str(prop)); !status) return status;
		}
		if (auto* native = yyjson_obj_get(root, "native"))
		{
			if (!yyjson_is_obj(native)) return fail(Errc::decode, "invalid native bindings");
			auto it = yyjson_obj_iter_with(native);
			while (auto* key = yyjson_obj_iter_next(&it))
			{
				auto* entry = yyjson_obj_iter_get_val(key);
				auto* index = yyjson_obj_get(entry, "query");
				auto* file = yyjson_obj_get(entry, "report");
				if (!path_value(key) || yyjson_obj_size(entry) != 2 || !yyjson_is_uint(index) || !path_value(file) ||
					yyjson_mut_obj_get(result.native, yyjson_get_str(key)))
					return fail(Errc::decode, "invalid native binding");
				if (auto status = result.add_native(base / yyjson_get_str(file), key, yyjson_get_uint(index), snapshot);
					!status)
					return status;
			}
		}
		return result.finish(snapshot);
	}

	export struct EvidenceSet
	{
		files::Json doc{nullptr, yyjson_doc_free};
		std::map<std::string, yyjson_val*> properties;
		std::map<std::string, std::string> native;
		std::set<std::string> decoders;

		static Result<EvidenceSet> load(Snapshot const& snap)
		{
			EvidenceSet result;
			auto bytes = files::read(location(snap), 256 << 20);
			if (!bytes)
			{
				if (bytes.error().detail == ENOENT) return result;
				return std::unexpected(bytes.error());
			}
			result.doc = files::json(*bytes);
			auto* root = yyjson_doc_get_root(result.doc.get());
			if (!same_build(root, snap) || files::string(yyjson_obj_get(root, "snapshot")) != snap.name() ||
				!yyjson_is_obj(yyjson_obj_get(root, "properties")) || !yyjson_is_obj(yyjson_obj_get(root, "native")) ||
				!string_list(yyjson_obj_get(root, "decoders")))
				return fail(Errc::decode, "invalid snapshot evidence");
			auto props = yyjson_obj_iter_with(yyjson_obj_get(root, "properties"));
			while (auto* key = yyjson_obj_iter_next(&props))
				result.properties.emplace(files::string(key), yyjson_obj_iter_get_val(key));
			auto functions = yyjson_obj_iter_with(yyjson_obj_get(root, "native"));
			while (auto* key = yyjson_obj_iter_next(&functions))
			{
				auto* hash = yyjson_obj_get(yyjson_obj_iter_get_val(key), "sha256");
				if (!sha(hash)) return fail(Errc::decode, "invalid function digest");
				result.native.emplace(files::string(key), files::string(hash));
			}
			auto it = yyjson_arr_iter_with(yyjson_obj_get(root, "decoders"));
			while (auto* v = yyjson_arr_iter_next(&it)) result.decoders.emplace(files::string(v));
			return result;
		}
	};
} // namespace retinue::inspect::script
