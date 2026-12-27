module;

#include <cerrno>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.cache.reader;
import retinue.result;
import retinue.inspect.output;
import retinue.warframe.resources;

namespace retinue::inspect
{
	export struct Cache
	{
		enum class Action
		{
			decoder,
			locate,
			packages,
			paths,
			read,
			extract,
			search
		};
		Action action{};
		std::string directory, package, path, prefix, needle;
		char split{};
		bool keep_going{}, stream{};
		std::size_t limit = 10000;
		std::size_t resource_limit = 64u << 20;
	};

	namespace
	{
		using namespace warframe;
		using Action = Cache::Action;
		using Value = yyjson_mut_val;

		bool describe(Record& out, Value* entry, Resource const& file, bool compressed)
		{
			return yyjson_mut_obj_add_strn(out.doc, entry, "split", &file.split, 1) &&
			       yyjson_mut_obj_add_str(out.doc, entry, "path", file.path.c_str()) &&
			       yyjson_mut_obj_add_uint(out.doc, entry, "size", file.size) &&
			       (!compressed || yyjson_mut_obj_add_uint(out.doc, entry, "compressed_size", file.compressed));
		}

		Status write(std::string const& path, std::string_view data)
		{
			std::error_code ec;
			auto parent = std::filesystem::path(path).parent_path();
			if (!parent.empty()) std::filesystem::create_directories(parent, ec);
			if (ec) return fail(Errc::io, "create resource directory", ec.value());
			std::FILE* stream = std::fopen(path.c_str(), "wb");
			if (!stream) return fail(Errc::io, "open output file", errno);
			auto n = std::fwrite(data.data(), 1, data.size(), stream);
			if (std::fclose(stream) || n != data.size()) return fail(Errc::io, "write resource output", errno);
			return {};
		}

		Status search(Cache const& query, Package& package, Decoder& decoder)
		{
			if (query.needle.empty() || !query.limit || !query.resource_limit)
				return fail(Errc::invalid, "empty search pattern or zero limit");
			Record report;
			if (!report.field("directory", query.directory.c_str()) || !report.field("package", query.package.c_str()))
				return fail(Errc::allocation, "search report");
			Value* results{};
			if (query.stream)
			{
				auto* options = yyjson_mut_obj_add_obj(report.doc, report.root, "options");
				auto* split = query.split ? yyjson_mut_strn(report.doc, &query.split, 1) : yyjson_mut_null(report.doc);
				auto* path =
					query.path.empty() ? yyjson_mut_null(report.doc) : yyjson_mut_str(report.doc, query.path.c_str());
				if (!yyjson_mut_obj_add_val(report.doc, options, "split", split) ||
					!yyjson_mut_obj_add_val(report.doc, options, "path", path) ||
					!yyjson_mut_obj_add_uint(report.doc, options, "max_matches", query.limit) ||
					!yyjson_mut_obj_add_uint(report.doc, options, "max_resource_bytes", query.resource_limit) ||
					!yyjson_mut_obj_add_bool(report.doc, options, "continue_on_error", query.keep_going))
					return fail(Errc::allocation, "search options");
				if (auto start = report.print("start", "game.cache"); !start) return start;
			}
			else
			{
				results = yyjson_mut_obj_add_arr(report.doc, report.root, "results");
				if (!results) return fail(Errc::allocation, "search results");
			}

			auto emit = [&](Resource const& file, std::size_t offset, std::optional<Error> error) -> Status
			{
				std::optional<Record> item;
				auto& out = query.stream ? item.emplace() : report;
				auto* entry = query.stream ? out.root : yyjson_mut_arr_add_obj(out.doc, results);
				if (error)
				{
					if (!yyjson_mut_obj_add_str(out.doc, entry, "kind", "error") ||
						!yyjson_mut_obj_add_strn(out.doc, entry, "split", &file.split, 1) ||
						!yyjson_mut_obj_add_str(out.doc, entry, "path", file.path.c_str()) ||
						!yyjson_mut_obj_add_strn(
							out.doc, entry, "error", error->operation.data(), error->operation.size()))
						return fail(Errc::allocation, "search error");
				}
				else
				{
					auto* resource = yyjson_mut_obj_add_obj(out.doc, entry, "resource");
					if (!describe(out, resource, file, true) ||
						!yyjson_mut_obj_add_str(out.doc, entry, "kind", "match") ||
						!yyjson_mut_obj_add_uint(out.doc, entry, "offset", offset))
						return fail(Errc::allocation, "search match");
				}
				return query.stream ? out.print("result", "game.cache") : Status{};
			};
			std::size_t resources{}, searched{}, matches{}, errors{};
			for (auto& file : package.entries())
			{
				++resources;
				auto data = package.read(file, decoder, query.resource_limit);
				if (!data)
				{
					if (auto sent = emit(file, 0, data.error()); !sent) return sent;
					++errors;
					if (!query.keep_going) break;
					continue;
				}
				std::size_t offset{};
				while ((offset = data->find(query.needle, offset)) != data->npos)
				{
					if (auto sent = emit(file, offset, {}); !sent) return sent;
					offset += query.needle.size();
					if (++matches == query.limit) break;
				}
				searched += matches == query.limit ? offset : data->size();
				if (matches == query.limit) break;
			}
			std::optional<Record> summary;
			auto& out = query.stream ? summary.emplace() : report;
			auto* totals = query.stream ? out.root : yyjson_mut_obj_add_obj(out.doc, out.root, "summary");
			if (!yyjson_mut_obj_add_uint(out.doc, totals, "resources", resources) ||
				!yyjson_mut_obj_add_uint(out.doc, totals, "searched_bytes", searched) ||
				!yyjson_mut_obj_add_uint(out.doc, totals, "matches", matches) ||
				!yyjson_mut_obj_add_uint(out.doc, totals, "errors", errors) ||
				!yyjson_mut_obj_add_bool(out.doc, totals, "truncated", errors || matches == query.limit))
				return fail(Errc::allocation, "search summary");
			if (auto sent = out.print(query.stream ? "summary" : nullptr, "game.cache"); !sent) return sent;
			if (errors) return fail(Errc::decode, "cache search incomplete");
			return {};
		}
	} // namespace

	export Status decoder_status(yyjson_mut_doc* doc, yyjson_mut_val* object)
	{
		Decoder decoder;
		auto ok = decoder.load();
		if (!yyjson_mut_obj_add_bool(doc, object, "available", bool(ok)) ||
			(ok && (!yyjson_mut_obj_add_str(doc, object, "backend", decoder.backend()) ||
					   !yyjson_mut_obj_add_strcpy(doc, object, "source", decoder.source().c_str()))) ||
			(!ok && !yyjson_mut_obj_add_str(doc, object, "error", ok.error().operation.data())))
			return fail(Errc::allocation, "decoder status");
		return {};
	}

	export Status run(Cache query)
	{
		Record out;
		if (query.action == Action::decoder)
		{
			if (auto status = decoder_status(out.doc, out.root); !status) return status;
			return out.print();
		}
		Decoder decoder;
		if (query.directory.empty())
		{
			auto path = cache_directory();
			if (!path) return std::unexpected(path.error());
			query.directory = std::move(*path);
		}
		if (query.action == Action::locate || query.action == Action::packages)
		{
			if (!out.field("directory", query.directory.c_str())) return fail(Errc::allocation, "cache path");
			if (query.action == Action::locate) return out.print();
			auto names = packages(query.directory);
			if (!names) return std::unexpected(names.error());
			auto* list = yyjson_mut_obj_add_arr(out.doc, out.root, "packages");
			for (auto& name : *names)
				if (!yyjson_mut_arr_add_str(out.doc, list, name.c_str()))
					return fail(Errc::allocation, "package names");
			return out.print();
		}

		Selection select;
		select.split = query.split;
		if (query.action == Action::read || query.action == Action::extract)
		{
			if (query.path.empty()) return fail(Errc::invalid, "missing resource path");
			select.exact = query.path;
		}
		else select.contains = query.path;
		auto package = Package::open(query.directory, query.package, select);
		if (!package) return std::unexpected(package.error());
		if (query.action == Action::search) return search(query, *package, decoder);
		auto entries = package->entries();
		if (!select.exact.empty() && entries.empty()) return fail(Errc::invalid, "resource not found");
		if (query.action == Action::read)
		{
			auto data = package->read(entries.front(), decoder, 512u << 20);
			if (!data) return std::unexpected(data.error());
			if (std::fwrite(data->data(), 1, data->size(), stdout) != data->size() || std::fflush(stdout))
				return fail(Errc::io, "write diagnostic output", errno);
			return {};
		}
		if (!out.field("cache_dir", query.directory.c_str()) || !out.field("package", query.package.c_str()))
			return fail(Errc::allocation, "resource report");
		bool extract = query.action == Action::extract;
		auto* list = yyjson_mut_obj_add_arr(out.doc, out.root, extract ? "resources" : "paths");
		std::vector<std::pair<std::string, std::string>> files;
		for (auto& file : entries)
		{
			auto* item = yyjson_mut_arr_add_obj(out.doc, list);
			if (!describe(out, item, file, !extract)) return fail(Errc::allocation, "resource details");
			if (!extract) continue;
			auto data = package->read(file, decoder, 512u << 20);
			if (!data) return std::unexpected(data.error());
			auto suffix = char(file.split - 'A' + 'a');
			auto& output = files.emplace_back(query.prefix + "." + suffix + ".raw", std::move(*data));
			if (!yyjson_mut_obj_add_strcpy(out.doc, item, "output", output.first.c_str()))
				return fail(Errc::allocation, "extraction path");
		}
		for (auto& [name, bytes] : files)
			if (auto done = write(name, bytes); !done) return done;
		return out.print();
	}
} // namespace retinue::inspect
