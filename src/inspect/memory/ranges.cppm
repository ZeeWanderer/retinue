module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.memory.ranges;
export import retinue.inspect.memory.capture;
export import retinue.inspect.output;
import retinue.inspect.files;
import retinue.inspect.process;
import retinue.warframe.process;

export namespace retinue::inspect::memory
{
	using session::Address;
	using session::Mapping;
	using session::Observation;
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	struct Range
	{
		Address start, end;
		auto size() const
		{
			return end - start;
		}
		bool contains(Address p) const
		{
			return start <= p && p < end;
		}
	};
	struct Slice : Range
	{
		Mapping const* region;
	};

	struct Source
	{
		Observation memory;
		pid_t pid;
		std::string path;
		unsigned schema{};
		std::string report;
		std::uint64_t timestamp{};
		files::Json manifest{nullptr, yyjson_doc_free};
		std::optional<session::Loaded> game;
		std::optional<session::FileIdentity> executable;
		bool warframe{};

		yyjson_val* document() const
		{
			return manifest ? yyjson_doc_get_root(manifest.get()) : nullptr;
		}
		yyjson_val* identity() const
		{
			auto root = document();
			auto id = yyjson_obj_get(schema == 1 ? yyjson_obj_get(root, "source") : root, "identity");
			return yyjson_is_obj(id) ? id : nullptr;
		}

		void describe_identity(Record& out, yyjson_mut_val* node) const
		{
			auto d = out.doc;
			if (game && executable)
				executable_identity(out, yyjson_mut_obj_add_obj(d, node, "identity"), *game, *executable);
			if (auto id = identity()) yyjson_mut_obj_add_val(d, node, "identity", yyjson_val_mut_copy(d, id));
		}

		void describe(Record& out, yyjson_mut_val* node) const
		{
			auto d = out.doc;
			yyjson_mut_obj_add_uint(d, node, "pid", pid);
			yyjson_mut_obj_add_str(d, node, "kind", game ? "live" : "capture");
			describe_identity(out, node);
			if (game) return;
			auto info = yyjson_mut_obj_add_obj(d, node, "capture");
			yyjson_mut_obj_add_str(d, info, "report", report.c_str());
			yyjson_mut_obj_add_uint(d, info, "schema", schema);
			yyjson_mut_obj_add_uint(d, info, "captured_at_unix_ms", timestamp);
			auto summary = yyjson_mut_obj_add_obj(d, info, "memory");
			auto& data = memory.capture();
			yyjson_mut_obj_add_uint(d, summary, "blocks", data.blocks.size());
			yyjson_mut_obj_add_uint(d, summary, "bytes", data.data.size());
			yyjson_mut_obj_add_bool(d, summary, "truncated", data.truncated);
		}

		void describe(Record& out) const
		{
			describe(out, yyjson_mut_obj_add_obj(out.doc, out.root, "source"));
		}

		bool image(Mapping const& region) const
		{
			if (!path.empty()) return path == region.path;
			return warframe && retinue::warframe::policy().accept_image(region.path);
		}

		Result<session::Executable> verified_file() const
		{
			if (path.empty() || path.contains('\0')) return fail(Errc::invalid, "missing executable path");
			auto file = game ? session::read_executable(*game) : session::read_executable(path);
			if (!file) return std::unexpected(file.error());
			auto saved = yyjson_obj_get(identity(), "executable");
			auto hash =
				executable ? std::string_view(executable->sha256) : files::string(yyjson_obj_get(saved, "sha256"));
			auto size = executable ? executable->size : capture::number(saved, "size");
			if (file->identity.sha256 != hash || file->identity.size != size)
				return fail(Errc::invalid, "observed executable identity does not match file");
			return file;
		}

		Result<Address> image_base() const
		{
			if (game) return game->base;
			for (auto& region : memory.regions())
				if (image(region)) return region.begin;
			return fail(Errc::invalid, "image mapping absent");
		}
	};

	Result<Source> open(std::optional<pid_t> pid, std::string const& path, session::Limits limits, bool game_scope)
	{
		if (!path.empty())
		{
			auto replay = capture::load(path, limits, game_scope);
			if (!replay) return std::unexpected(replay.error());
			Source source{std::move(replay->memory), replay->pid, {}, replay->schema, std::move(replay->report),
				replay->timestamp, std::move(replay->manifest), {}, {}, game_scope};
			source.path = files::string(yyjson_obj_get(yyjson_obj_get(source.identity(), "executable"), "path"));
			return source;
		}
		auto game = [&]() -> Result<session::Loaded>
		{
			if (!game_scope) return session::process_image(pid.value_or(0));
			auto state = session::discover(warframe::policy(), pid);
			if (!state) return std::unexpected(state.error());
			if (!state->game) return fail(Errc::invalid, "Warframe is not running");
			return std::move(*state->game);
		}();
		if (!game) return std::unexpected(game.error());
		auto id = session::fingerprint(*game);
		if (!id) return std::unexpected(id.error());
		auto observation = Observation::live(*game, limits);
		if (!observation) return std::unexpected(observation.error());
		return Source{std::move(*observation), game->process.pid, game->path, 0, {}, 0,
			files::Json(nullptr, yyjson_doc_free), std::move(*game), std::move(*id), game_scope};
	}

	struct Selection
	{
		std::string_view scope = "research";
		std::vector<Range> ranges;

		bool matches(Source const& source, Mapping const& m) const
		{
			if (!m.readable()) return false;
			if (scope == "readable") return true;
			bool heap = m.heap();
			if (scope == "heap") return heap;
			return (scope == "research" && heap) || source.image(m);
		}

		std::vector<Slice> select(Source const& source) const
		{
			auto requested = ranges;
			std::ranges::sort(requested, {}, &Range::start);
			std::vector<Range> merged;
			for (auto r : requested)
			{
				if (!merged.empty() && merged.back().end >= r.start)
					merged.back().end = std::max(merged.back().end, r.end);
				else merged.push_back(r);
			}
			std::vector<Slice> slices;
			std::size_t next = 0;
			auto select = [&](Mapping const& m, Range range)
			{
				if (!matches(source, m)) return;
				auto append = [&](Range part)
				{
					if (!slices.empty() && slices.back().end == part.start && !source.memory.is_live() &&
						slices.back().region->permissions == m.permissions && slices.back().region->path == m.path)
						slices.back().end = part.end;
					else slices.push_back({part, &m});
				};
				if (merged.empty()) return append(range);
				while (next < merged.size() && merged[next].end <= range.start) ++next;
				for (auto i = next; i < merged.size() && merged[i].start < range.end; ++i)
					append({std::max(range.start, merged[i].start), std::min(range.end, merged[i].end)});
			};
			if (source.memory.is_live())
			{
				for (auto& m : source.memory.regions()) select(m, {m.begin, m.end});
			}
			else
			{
				for (auto b : source.memory.capture().blocks)
					select(*source.memory.mapping(b.address, 1), {b.address, b.address + b.size});
			}
			return slices;
		}

		void describe(Record& out, yyjson_mut_val* parent) const
		{
			auto node = yyjson_mut_obj_add_obj(out.doc, parent, "selection");
			yyjson_mut_obj_add_strn(out.doc, node, "scope", scope.data(), scope.size());
			auto list = yyjson_mut_obj_add_arr(out.doc, node, "ranges");
			for (auto range : ranges)
			{
				auto r = yyjson_mut_arr_add_obj(out.doc, list);
				yyjson_mut_obj_add_uint(out.doc, r, "start", range.start);
				yyjson_mut_obj_add_uint(out.doc, r, "end", range.end);
			}
		}
	};

	Status maps(Source const& source)
	{
		Record out;
		source.describe(out);
		auto describe = [&](yyjson_mut_val* list, Range range, Mapping const& m)
		{
			auto n = yyjson_mut_arr_add_obj(out.doc, list);
			yyjson_mut_obj_add_uint(out.doc, n, "start", range.start);
			yyjson_mut_obj_add_uint(out.doc, n, "end", range.end);
			yyjson_mut_obj_add_str(out.doc, n, "permissions", m.permissions.c_str());
			yyjson_mut_obj_add_str(out.doc, n, "path", m.path.c_str());
		};
		auto all = yyjson_mut_obj_add_arr(out.doc, out.root, "regions");
		for (auto& m : source.memory.regions()) describe(all, {m.begin, m.end}, m);
		auto ranges = yyjson_mut_obj_add_arr(out.doc, out.root, "searchable_ranges");
		for (auto slice : Selection{}.select(source)) describe(ranges, slice, *slice.region);
		return out.print();
	}

	Status read(Source& source, Range range)
	{
		if (range.size() > (1 << 20)) return fail(Errc::invalid, "read exceeds 1 MiB");
		std::string bytes(range.size(), '\0');
		if (auto ok = source.memory.read(range.start, bytes); !ok) return ok;
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during read");
		return files::output(bytes);
	}

	std::string hex(std::string_view bytes)
	{
		constexpr char digits[] = "0123456789abcdef";
		std::string result;
		result.reserve(bytes.size() * 2);
		for (unsigned char c : bytes)
		{
			result += digits[c >> 4];
			result += digits[c & 15];
		}
		return result;
	}
} // namespace retinue::inspect::memory
