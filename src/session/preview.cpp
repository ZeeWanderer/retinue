module;

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fcntl.h>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.preview;
import retinue.tool;
import retinue.compute;

namespace retinue::preview
{
	namespace
	{
		using namespace std::chrono_literals;
		using session::Fd;
		namespace fs = std::filesystem;

		Result<std::string> program(char const* override, char const* name)
		{
			std::string file = override && *override ? override : name;
			if (file.contains('/')) return file;
			auto* path = std::getenv("PATH");
			std::string_view dirs = path ? path : "";
			while (!dirs.empty())
			{
				auto end = dirs.find(':');
				auto dir = dirs.substr(0, end);
				if (!dir.empty())
				{
					auto target = fs::path(dir) / file;
					if (!::access(target.c_str(), X_OK)) return target.native();
				}
				if (end == dirs.npos) break;
				dirs.remove_prefix(end + 1);
			}
			return fail(Errc::io, "preview program not found in PATH");
		}

		Result<paint::Extent> checked(std::uint64_t w, std::uint64_t h)
		{
			if (!w || !h || w > 16384 || h > 16384 || w * h > 40'000'000)
				return fail(Errc::invalid, "preview dimensions");
			return paint::Extent{int(w), int(h)};
		}

		Status send_frame(int fd, std::span<std::uint8_t const> bytes)
		{
			session::Poll poll;
			auto stream = poll.add(fd, true);
			auto until = session::Poll::Clock::now() + 30s;
			while (!bytes.empty())
			{
				auto n = ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
				if (n < 0 && errno == EINTR) continue;
				if (n < 0 && errno == EAGAIN)
				{
					if (!poll.wait(until) || !poll.writable(stream)) return fail(Errc::io, "video encoder stalled");
					continue;
				}
				if (n <= 0) return fail(Errc::io, "write video frame", errno);
				bytes = bytes.subspan(n);
			}
			return {};
		}

		Status save_png(fs::path const& out, std::span<std::uint8_t const> bytes)
		{
			Fd file(::open(out.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644));
			if (file.get() < 0) return fail(Errc::io, "create PNG", errno);
			while (!bytes.empty())
			{
				auto n = ::write(file.get(), bytes.data(), bytes.size());
				if (n < 0 && errno == EINTR) continue;
				if (n <= 0) return fail(Errc::io, "write PNG", errno);
				bytes = bytes.subspan(n);
			}
			return {};
		}

		Result<ui::Frame> draw(compute::Executor& executor, ui::Surface& surface, paint::Buffer buffer,
			ui::ViewTree& tree, ui::Fonts const& fonts, ui::Time time)
		{
			auto snapshot = tree.update(time);
			if (!snapshot) return std::unexpected(snapshot.error());
			auto [w, h] = buffer.size();
			compute::Graph graph;
			auto frame = surface.draw(
				graph, std::move(buffer), std::move(*snapshot), {double(w), double(h)}, fonts, {time, {}, false});
			if (!frame) return std::unexpected(frame.error());
			std::promise<Result<ui::Frame>> completion;
			auto ready = completion.get_future();
			auto submitted = std::move(graph).submit(executor, *frame,
				[sink = std::move(completion)](Result<ui::Frame> result) mutable noexcept
				{ sink.set_value(std::move(result)); });
			if (!submitted) return std::unexpected(submitted.error());
			return ready.get();
		}
	} // namespace

	Status Sequence::present(ui::ViewTree& tree, ui::Time time)
	{
		if (!buffer_)
		{
			auto allocated = paint::Buffer::allocate(size_);
			if (!allocated) return std::unexpected(allocated.error());
			buffer_ = std::move(*allocated);
		}
		auto frame = draw(executor_, surface_, std::move(*buffer_), tree, fonts_, time);
		buffer_.reset();
		if (!frame) return std::unexpected(frame.error());
		if (!surface_.present(*frame, [](auto const&, auto const&) noexcept { return true; }))
			return fail(Errc::raster, "preview rejected");
		buffer_ = std::move(*frame).release();
		accepted()->publishScroll(tree);
		return {};
	}

	Result<std::vector<std::uint8_t>> Sequence::encode(std::optional<paint::Rect> crop) const
	{
		if (!buffer_ || !accepted()) return fail(Errc::invalid, "no accepted preview");
		return crop ? paint::png(*buffer_, *crop) : paint::png(*buffer_);
	}

	Status Sequence::save(fs::path const& path, std::optional<paint::Rect> crop) const
	{
		auto png = encode(crop);
		if (!png) return std::unexpected(png.error());
		std::error_code ec;
		if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
		if (ec) return fail(Errc::io, "preview directory", unsigned(ec.value()));
		return save_png(path, *png);
	}

	Result<paint::Extent> dimensions(char const* size, char const* detector)
	{
		if (size)
		{
			std::string_view text(size);
			auto end = text.data() + text.size();
			unsigned w{}, h{};
			auto first = std::from_chars(text.data(), end, w);
			if (first.ec == std::errc{} && first.ptr != end && (*first.ptr == 'x' || *first.ptr == 'X'))
			{
				auto second = std::from_chars(first.ptr + 1, end, h);
				if (second.ec == std::errc{} && second.ptr == end) return checked(w, h);
			}
			return fail(Errc::invalid, "expected preview size WIDTHxHEIGHT");
		}
		auto tool = program(detector, "kscreen-doctor");
		if (!tool) return std::unexpected(tool.error());
		Fd fd(::memfd_create("retinue-screen", MFD_CLOEXEC));
		if (fd.get() < 0) return fail(Errc::io, "screen description", errno);
		char option[] = "-j";
		char* argv[]{tool->data(), option, nullptr};
		auto result = session::run_tool(argv, 5s, {-1, fd.get(), -1});
		if (!result || *result) return fail(Errc::io, "query screen size with kscreen-doctor");
		auto length = ::lseek(fd.get(), 0, SEEK_END);
		if (length <= 0 || length > 4 * 1024 * 1024) return fail(Errc::invalid, "screen description size");
		std::string bytes(length, '\0');
		if (::pread(fd.get(), bytes.data(), length, 0) != length) return fail(Errc::io, "read screen description");
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> json(
			yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
		if (!json) return fail(Errc::decode, "screen description");
		auto* outputs = yyjson_obj_get(yyjson_doc_get_root(json.get()), "outputs");
		yyjson_val* chosen = nullptr;
		auto priority = [](yyjson_val* output)
		{
			auto* p = yyjson_obj_get(output, "priority");
			return yyjson_is_uint(p) ? yyjson_get_uint(p) : UINT64_MAX;
		};
		yyjson_val* entry;
		std::size_t i, n;
		yyjson_arr_foreach(outputs, i, n, entry)
		{
			if (yyjson_is_true(yyjson_obj_get(entry, "enabled")) && (!chosen || priority(entry) < priority(chosen)))
				chosen = entry;
		}
		if (!chosen) return fail(Errc::invalid, "no enabled output");
		auto* bounds = yyjson_obj_get(chosen, "size");
		return checked(
			yyjson_get_uint(yyjson_obj_get(bounds, "width")), yyjson_get_uint(yyjson_obj_get(bounds, "height")));
	}

	Status render(compute::Executor& executor, ui::ViewTree tree, ui::Fonts fonts, paint::Extent extent,
		fs::path const& output, unsigned fps, unsigned seconds, Sample sample, char const* encoder)
	{
		std::error_code ec;
		auto path = fs::absolute(output, ec);
		if (!ec) fs::create_directories(path.parent_path(), ec);
		if (ec) return fail(Errc::io, "preview directory", unsigned(ec.value()));
		Sequence sequence(executor, std::move(fonts), extent);
		auto emit = [&](int stream) -> Status
		{
			for (unsigned i = 0; i < (fps ? fps * seconds : 1); ++i)
			{
				auto elapsed = std::chrono::duration<double>(fps ? double(i) / fps : 0);
				if (sample) sample(elapsed.count());
				auto time = ui::Time{} + std::chrono::duration_cast<ui::Time::duration>(elapsed);
				if (auto ok = sequence.present(tree, time); !ok) return ok;
				if (stream < 0) return sequence.save(path);
				auto png = sequence.encode();
				if (!png) return std::unexpected(png.error());
				if (auto ok = send_frame(stream, *png); !ok) return ok;
			}
			return {};
		};
		if (!fps) return emit(-1);
		if (fps > 120 || !seconds || seconds > 300) return fail(Errc::invalid, "preview duration");
		auto tool = program(encoder, "ffmpeg");
		if (!tool) return std::unexpected(tool.error());
		// One frame in flight. A failed encoder must not raise SIGPIPE or leave a child behind.
		int pair[2];
		if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return fail(Errc::io, "video stream", errno);
		Fd reader(pair[0]), writer(pair[1]);
		std::string args[]{*tool, "-loglevel", "error", "-y", "-f", "image2pipe", "-framerate", std::to_string(fps),
			"-vcodec", "png", "-i", "pipe:0", "-c:v", "libvpx-vp9", "-lossless", "1", "-pix_fmt", "yuva420p", "-f",
			"webm", path.native()};
		std::vector<char*> argv;
		for (auto& arg : args) argv.push_back(arg.data());
		argv.push_back(nullptr);
		auto child = session::spawn_tool(argv.data(), {reader.get(), -1, STDERR_FILENO});
		if (!child) return std::unexpected(child.error());
		reader = Fd{};
		auto sent = emit(writer.get());
		writer = Fd{};
		auto rc = session::finish_tool(*child, sent ? 60s : 1s);
		if (!sent) return sent;
		if (!rc) return std::unexpected(rc.error());
		if (*rc) return fail(Errc::io, "video encoder failed", unsigned(*rc));
		return {};
	}
} // namespace retinue::preview
