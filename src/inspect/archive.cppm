module;

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.archive;
import retinue.loop;
import retinue.inspect.output;

namespace retinue::inspect
{
	export struct Archive
	{
		enum class Action
		{
			verify,
			list,
			get
		};
		Action action;
		std::string file;
		std::optional<std::string> expected;
		std::size_t index{};
		std::optional<std::string_view> (*adapter)(std::string_view){};
	};

	namespace
	{
		using Document = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

		std::string_view str(yyjson_val* value)
		{
			if (!yyjson_is_str(value)) return {};
			return {yyjson_get_str(value), yyjson_get_len(value)};
		}

		std::string_view kind(yyjson_val* query)
		{
			auto* key = yyjson_obj_get(query, "kind");
			return yyjson_is_str(key) ? str(key) : "unknown";
		}

		Status normalize(std::string& sha)
		{
			if (sha.size() != 64) return fail(Errc::invalid, "invalid executable SHA-256");
			for (auto& c : sha)
			{
				if (c >= 'A' && c <= 'F') c += 'a' - 'A';
				if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f'))
					return fail(Errc::invalid, "invalid executable SHA-256");
			}
			return {};
		}

		Result<Document> read(char const* path, std::vector<char>& storage)
		{
			session::Fd file(::open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK));
			if (file.get() < 0) return fail(Errc::io, "open report", errno);
			struct stat s{};
			if (::fstat(file.get(), &s) < 0) return fail(Errc::io, "inspect report size", errno);
			if (!S_ISREG(s.st_mode) || s.st_size <= 0 || s.st_size > (256 << 20))
				return fail(Errc::invalid, "expected a nonempty report up to 256 MiB");
			auto size = std::size_t(s.st_size);
			storage.resize(size + YYJSON_PADDING_SIZE);
			for (std::size_t at = 0; at < size;)
			{
				auto n = ::read(file.get(), storage.data() + at, size - at);
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "read report", n < 0 ? errno : 0);
				at += n;
			}
			Document report(yyjson_read(storage.data(), size, YYJSON_READ_INSITU), yyjson_doc_free);
			if (!report) return fail(Errc::decode, "invalid report JSON");
			return report;
		}

		Status describe(Record& out, Archive const& file, yyjson_val* root)
		{
			auto* producer = yyjson_obj_get(root, "producer");
			auto* program = yyjson_obj_get(root, "program");
			auto* queries = yyjson_obj_get(root, "queries");
			if (str(yyjson_obj_get(root, "schema")) != "wfinspect.ghidra-report" ||
				yyjson_get_uint(yyjson_obj_get(root, "schema_version")) != 1 ||
				str(yyjson_obj_get(producer, "name")) != "ExportWfinspectReport" ||
				yyjson_get_uint(yyjson_obj_get(producer, "version")) != 1 || (queries && !yyjson_is_arr(queries)))
				return fail(Errc::decode, "unsupported report schema or producer");

			std::string sha(str(yyjson_obj_get(program, "sha256")));
			if (auto valid = normalize(sha); !valid) return valid;
			if (file.expected)
			{
				auto expected = *file.expected;
				if (auto valid = normalize(expected); !valid) return valid;
				if (expected != sha) return fail(Errc::invalid, "report executable SHA-256 mismatch");
			}
			auto* p = yyjson_mut_obj(out.doc);
			for (auto key : {"name", "path", "format", "image_base", "language", "compiler"})
			{
				auto* value = yyjson_obj_get(program, key);
				if (!yyjson_is_str(value)) return fail(Errc::decode, "invalid report program");
				if (!yyjson_mut_obj_add_strn(out.doc, p, key, yyjson_get_str(value), yyjson_get_len(value)))
					return fail(Errc::allocation, "report program");
			}
			auto* counts = yyjson_mut_obj(out.doc);
			if (!yyjson_mut_obj_add_strcpy(out.doc, p, "sha256", sha.c_str()) ||
				!out.field("path", file.file.c_str()) || !out.field("schema", "wfinspect.ghidra-report") ||
				!out.number("schema_version", 1) || !out.put("producer", yyjson_val_mut_copy(out.doc, producer)) ||
				!out.put("program", p) || !out.number("query_count", yyjson_arr_size(queries)) ||
				!out.put("query_kinds", counts))
				return fail(Errc::allocation, "report summary");
			if (file.adapter)
			{
				auto id = file.adapter(sha);
				auto* match = yyjson_mut_obj(out.doc);
				if (!yyjson_mut_obj_add_str(out.doc, match, "status", id ? "supported" : "unknown_build") ||
					(id && !yyjson_mut_obj_add_strn(out.doc, match, "id", id->data(), id->size())) ||
					!out.put("adapter", match))
					return fail(Errc::allocation, "report adapter");
			}

			std::map<std::string_view, std::size_t> frequencies;
			std::size_t i, size;
			yyjson_val* query;
			yyjson_arr_foreach(queries, i, size, query)++ frequencies[kind(query)];
			for (auto [label, n] : frequencies)
				if (!yyjson_mut_obj_add(
						counts, yyjson_mut_strn(out.doc, label.data(), label.size()), yyjson_mut_uint(out.doc, n)))
					return fail(Errc::allocation, "query counts");
			return {};
		}
	} // namespace

	export Result<yyjson_val*> report_query(yyjson_val* root, std::string_view identity, std::size_t index)
	{
		Archive file{};
		file.expected = identity;
		Record out;
		if (auto status = describe(out, file, root); !status) return std::unexpected(status.error());
		auto* query = yyjson_arr_get(yyjson_obj_get(root, "queries"), index);
		if (!query) return fail(Errc::invalid, "report query index out of range");
		return query;
	}

	export Status run(Archive const& file)
	{
		std::vector<char> storage;
		auto data = read(file.file.c_str(), storage);
		if (!data) return std::unexpected(data.error());
		auto* root = yyjson_doc_get_root(data->get());
		Record out;
		if (auto summary = describe(out, file, root); !summary) return summary;
		if (file.action == Archive::Action::verify) return out.print();

		auto* queries = yyjson_obj_get(root, "queries");
		auto* report = std::exchange(out.root, yyjson_mut_obj(out.doc));
		if (!out.put("report", report)) return fail(Errc::allocation, "report");
		if (file.action == Archive::Action::get)
		{
			auto* entry = yyjson_arr_get(queries, file.index);
			if (!entry) return fail(Errc::invalid, "report query index out of range");
			if (!out.number("index", file.index) || !out.put("query", yyjson_val_mut_copy(out.doc, entry)))
				return fail(Errc::allocation, "query");
		}
		else
		{
			auto* list = yyjson_mut_arr(out.doc);
			if (!out.put("queries", list)) return fail(Errc::allocation, "query list");
			std::size_t i, size;
			yyjson_val* query;
			yyjson_arr_foreach(queries, i, size, query)
			{
				auto* item = yyjson_mut_arr_add_obj(out.doc, list);
				auto label = kind(query);
				auto* input = yyjson_obj_get(query, "input");
				if (!yyjson_mut_obj_add_uint(out.doc, item, "index", i) ||
					!yyjson_mut_obj_add_strn(out.doc, item, "kind", label.data(), label.size()) ||
					(input && !yyjson_mut_obj_add_val(out.doc, item, "input", yyjson_val_mut_copy(out.doc, input))))
					return fail(Errc::allocation, "query metadata");
			}
		}
		return out.print();
	}
} // namespace retinue::inspect
