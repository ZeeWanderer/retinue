module;

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.memory.capture;
import retinue.inspect.files;
import retinue.inspect.output;
export import retinue.recording;

namespace retinue::inspect::capture
{
	namespace fs = std::filesystem;
	using namespace session;

	export Result<std::string> read(fs::path const& path, std::size_t limit)
	{
		Fd file(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
		if (file.get() < 0) return fail(Errc::io, "open capture file", errno);
		struct stat st{};
		if (::fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || std::size_t(st.st_size) > limit)
			return fail(Errc::invalid, "invalid capture file size or type");
		auto data = files::read(file.get(), limit);
		if (!data) return std::unexpected(data.error());
		if (data->size() != std::size_t(st.st_size)) return fail(Errc::invalid, "capture file changed");
		return data;
	}

	export std::optional<std::uint64_t> number(yyjson_val* obj, char const* key)
	{
		auto v = yyjson_obj_get(obj, key);
		if (!yyjson_is_uint(v)) return {};
		return yyjson_get_uint(v);
	}

	export struct Replay
	{
		Observation memory;
		pid_t pid;
		std::uint64_t timestamp;
		unsigned schema;
		std::string report;
		files::Json manifest;
	};

	export Result<Replay> load(fs::path const& path, Limits limits, bool allow_ui = false)
	{
		std::error_code ec;
		auto report = fs::is_directory(path, ec) ? path / "memory.json" : path;
		auto directory = report.parent_path();
		if (allow_ui && fs::is_directory(path, ec) && !fs::exists(report, ec) && !ec) report = directory / "ui.json";
		auto bytes = read(report, 16 << 20);
		if (!bytes) return std::unexpected(bytes.error());
		auto doc = files::json(*bytes);
		if (!doc) return fail(Errc::decode, "invalid memory capture JSON");
		auto obj = yyjson_doc_get_root(doc.get());
		auto schema = number(obj, "schema");
		if (!schema || (*schema != 1 && !(allow_ui && *schema >= 2 && *schema <= 5)))
			return fail(Errc::decode, "unsupported memory capture schema");
		bool ui = *schema != 1;
		auto header = ui ? yyjson_obj_get(obj, "memory") : obj;
		if (ui && files::string(yyjson_obj_get(header, "file")) != "scaleform-memory.bin")
			return fail(Errc::decode, "unexpected UI memory file");
		auto pid = number(yyjson_obj_get(obj, ui ? "snapshot" : "source"), "pid");
		auto timestamp = number(obj, "captured_at_unix_ms");
		auto length = number(header, "bytes");
		auto truncated = yyjson_obj_get(header, "truncated");
		auto blocks = yyjson_obj_get(header, "blocks");
		if (!pid || !*pid || *pid > INT32_MAX || !timestamp || !length || *length > (32u << 20) ||
			!yyjson_is_bool(truncated) || !yyjson_is_arr(blocks) || yyjson_arr_size(blocks) > 65536)
			return fail(Errc::decode, "unsupported or oversized memory capture");
		auto maps = read(directory / "maps.txt", 32 << 20);
		if (!maps) return std::unexpected(maps.error());
		auto data = read(directory / (ui ? "scaleform-memory.bin" : "memory.bin"), *length);
		if (!data) return std::unexpected(data.error());
		if (data->size() != *length) return fail(Errc::decode, "capture memory size differs from manifest");
		Capture capture{std::move(*data), {}, yyjson_get_bool(truncated)};
		capture.blocks.reserve(yyjson_arr_size(blocks));
		auto it = yyjson_arr_iter_with(blocks);
		while (auto block = yyjson_arr_iter_next(&it))
		{
			auto address = number(block, "address"), offset = number(block, "file_offset"),
				 size = number(block, "length");
			if (!address || !offset || !size) return fail(Errc::decode, "invalid memory block");
			capture.blocks.push_back({*address, *offset, *size});
		}
		auto memory = Observation::replay(std::move(*maps), std::move(capture), limits);
		if (!memory) return std::unexpected(memory.error());
		auto id = yyjson_obj_get(ui ? obj : yyjson_obj_get(obj, "source"), "identity");
		if (yyjson_is_obj(id) && number(id, "pid") != pid)
			return fail(Errc::decode, "capture executable identity mismatch");
		return Replay{std::move(*memory), pid_t(*pid), *timestamp, unsigned(*schema), report.string(), std::move(doc)};
	}

	export Status bundle(fs::path const& path, Observation const& source, char const* binary, char const* index,
		std::string_view json, char const* name = nullptr, std::string_view manifest = {})
	{
		if (!source.current()) return fail(Errc::invalid, "process changed before capture publication");
		if (json.size() > (16u << 20)) return fail(Errc::invalid, "capture metadata exceeds limit");
		auto dir = Recording::create(path);
		if (!dir) return std::unexpected(dir.error());
		return dir->bundle(source, binary, index, json, name, manifest);
	}

	export Status publish(fs::path const& path, Observation const& source, Record& report, std::uint64_t timestamp,
		bool incomplete, char const* name = nullptr, std::string_view manifest = {})
	{
		auto& capture = source.recorded();
		if (capture.data.size() > (32u << 20) || capture.blocks.size() > 65536)
			return fail(Errc::invalid, "recording exceeds capture limits");
		report.number("schema", 1);
		report.number("captured_at_unix_ms", timestamp);
		report.number("duration_ms", source.elapsed().count());
		report.number("bytes", capture.data.size());
		yyjson_mut_obj_add_bool(report.doc, report.root, "truncated", capture.truncated || incomplete);
		for (auto field : {"roots", "walks"})
			if (!yyjson_mut_obj_get(report.root, field)) yyjson_mut_obj_add_arr(report.doc, report.root, field);
		auto blocks = yyjson_mut_obj_add_arr(report.doc, report.root, "blocks");
		for (auto range : capture.blocks)
		{
			auto node = yyjson_mut_arr_add_obj(report.doc, blocks);
			yyjson_mut_obj_add_uint(report.doc, node, "address", range.address);
			yyjson_mut_obj_add_uint(report.doc, node, "length", range.size);
			yyjson_mut_obj_add_uint(report.doc, node, "file_offset", range.offset);
		}
		files::JsonText json(yyjson_mut_val_write(report.root, 0, nullptr), std::free);
		if (!json) return fail(Errc::decode, "serialize capture metadata");
		return bundle(path, source, "memory.bin", "memory.json", json.get(), name, manifest);
	}

	export Status save(fs::path const& path, Observation const& source, pid_t pid, std::uint64_t timestamp,
		char const* name, std::string_view manifest)
	{
		Record report;
		auto owner = yyjson_mut_obj_add_obj(report.doc, report.root, "source");
		yyjson_mut_obj_add_uint(report.doc, owner, "pid", pid);
		yyjson_mut_obj_add_str(report.doc, owner, "kind", "live");
		return publish(path, source, report, timestamp, false, name, manifest);
	}
} // namespace retinue::inspect::capture
