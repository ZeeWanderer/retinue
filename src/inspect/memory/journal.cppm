module;

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <yyjson.h>

export module retinue.inspect.memory.journal;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.launch;

export namespace retinue::inspect::journal
{
	using namespace std::chrono;

	struct Options
	{
		microseconds duration;
		milliseconds interval;
		std::uint64_t limit;
	};

	struct Summary
	{
		std::uint64_t samples{}, skipped{}, elapsed{}, total{}, maximum{}, unavailable{}, retained{};
		bool full{};
		Status status;

		void write(Fields out) const
		{
			out.number("samples", samples);
			out.number("skipped_polls", skipped);
			out.number("elapsed_ms", elapsed);
			out.number("sample_us_mean", total / std::max<std::uint64_t>(samples, 1));
			out.number("sample_us_max", maximum);
			out.number("unavailable_reads", unavailable);
			if (retained) out.number("retained_through_sample", retained - 1);
			out.text("stop", !status ? "error" : full ? "byte_limit" : "duration");
			if (!status) out.text("error", status.error().operation);
		}
	};

	constexpr std::size_t max_line = 2u << 20;
	class Writer
	{
		session::Fd file;
		steady_clock::time_point start = steady_clock::now();
		std::uint64_t left;

	public:
		Summary summary;

		Writer(session::Fd fd, std::uint64_t limit) : file(std::move(fd)), left(limit) {}

		Status append(char const* kind, Record& record, bool final = false)
		{
			auto d = record.doc;
			auto row = yyjson_mut_obj(d);
			yyjson_mut_obj_add_str(d, row, "kind", kind);
			yyjson_mut_obj_add_uint(
				d, row, "unix_ms", duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
			yyjson_mut_obj_add_uint(
				d, row, "elapsed_us", duration_cast<microseconds>(steady_clock::now() - start).count());
			yyjson_mut_obj_add_val(d, row, "data", final ? yyjson_mut_val_mut_copy(d, record.root) : record.root);
			std::size_t size = 0;
			files::JsonText line(yyjson_mut_val_write(row, 0, &size), std::free);
			if (!line || size >= max_line) return fail(Errc::decode, "record exceeds 2 MiB or contains invalid text");
			if (size + 1 + (final ? 0 : 16384) > left)
			{
				if (final) return fail(Errc::invalid, "no room for final summary");
				summary.full = true;
				return {};
			}
			line.get()[size] = '\n';
			left -= size + 1;
			return files::output({line.get(), size + 1}, file.get());
		}

		Status finish(Record& record)
		{
			if (auto done = append("summary", record, true); !done) return done;
			if (::fdatasync(file.get())) return fail(Errc::io, "sync recording", errno);
			return {};
		}
	};

	template <class Header, class Sample, class Describe>
	Status record(std::string const& path, char const* schema, Options options, Header header, Sample sample,
		Describe describe, char const* stream = nullptr)
	{
		session::Fd file(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
		if (file.get() < 0) return fail(Errc::io, "recording requires a new file", errno);
		Writer writer(std::move(file), options.limit);
		Record first;
		first.field("schema", schema);
		first.number("version", 1);
		first.number("interval_ms", options.interval.count());
		yyjson_mut_obj_add_real(first.doc, first.root, "seconds", duration<double>(options.duration).count());
		first.number("max_bytes", options.limit);
		header(first, yyjson_mut_obj_add_obj(first.doc, first.root, "source"));
		if (auto ok = writer.append("start", first); !ok) return ok;
		auto& stats = writer.summary;
		if (stats.full) return fail(Errc::invalid, "recording header exceeds byte budget");
		auto start = steady_clock::now();
		auto end = start + options.duration;
		auto next = start;
		while (!stats.full)
		{
			std::this_thread::sleep_until(std::min(next, end));
			auto before = steady_clock::now();
			if (before >= end) break;
			stats.status = sample(writer, stats.samples++);
			auto now = steady_clock::now();
			std::uint64_t elapsed = duration_cast<microseconds>(now - before).count();
			stats.maximum = std::max(stats.maximum, elapsed);
			stats.total += elapsed;
			if (!stats.status || stats.full) break;
			stats.retained = stats.samples;
			next += options.interval;
			if (now >= next)
			{
				auto missed = (now - next) / options.interval + 1;
				stats.skipped += missed;
				next += missed * options.interval;
				Record gap;
				gap.number("skipped_polls", missed);
				if (auto ok = writer.append("sampling_gap", gap); !ok) return ok;
			}
		}
		stats.elapsed = duration_cast<milliseconds>(steady_clock::now() - start).count();
		Record output;
		describe(Fields{output, output.root}, stats);
		if (auto ok = writer.finish(output); !ok) return ok;
		if (auto ok = stream ? output.print("summary", stream) : output.print(); !ok) return ok;
		return stats.status;
	}

	// A missing newline at EOF is an interrupted write, not a committed record.
	template <class Accept>
	Result<bool> replay(std::string const& path, Accept accept)
	{
		session::Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
		struct stat st{};
		if (file.get() < 0 || ::fstat(file.get(), &st) || !S_ISREG(st.st_mode) || st.st_size > 1ll << 30)
			return fail(Errc::invalid, "expected a recording file of at most 1 GiB");
		std::array<char, 65536> buffer;
		std::string partial;
		bool complete = false;
		auto remaining = st.st_size;
		while (remaining)
		{
			auto n = ::read(file.get(), buffer.data(), std::min<std::size_t>(buffer.size(), remaining));
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return fail(Errc::io, "reading recording");
			remaining -= n;
			std::string_view data(buffer.data(), n);
			while (!data.empty())
			{
				if (complete) return fail(Errc::invalid, "data follows recording summary");
				auto end = data.find('\n');
				auto line = data.substr(0, end);
				if (partial.size() + line.size() >= max_line) return fail(Errc::invalid, "oversized recording line");
				partial.append(line);
				if (end == data.npos) break;
				auto doc = files::json(partial);
				if (!doc) return fail(Errc::decode, "invalid recording line");
				auto root = yyjson_doc_get_root(doc.get());
				auto kind = files::string(yyjson_obj_get(root, "kind"));
				auto payload = yyjson_obj_get(root, "data");
				if (!yyjson_is_obj(payload)) return fail(Errc::decode, "missing recording payload");
				complete = kind == "summary";
				if (auto ok = accept(kind, payload, std::move(doc)); !ok) return std::unexpected(ok.error());
				partial.clear();
				data.remove_prefix(end + 1);
			}
		}
		return complete;
	}
} // namespace retinue::inspect::journal
