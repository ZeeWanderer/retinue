module;
#include <array>
#include <cstdint>
#include <csignal>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <uv.h>

module retinue.daemon.warframe.overframe.service;
import :browser_p;
import retinue.daemon.http;

namespace retinue::service::overframe
{
	// One browser owns the profile at a time. The response pipe and the child
	// can finish in either order; release the profile only after both have closed.
	struct Browser::Child
	{
		Browser& owner;
		std::uint64_t ticket;
		Reply reply;
		std::string command, data;
		uv_process_t process{};
		uv_pipe_t pipe{};
		uv_write_t write{};
		std::array<char, 16384> buffer{};
		int closing = 2;
		long status = 502;
		bool failed{}, exited{};

		static void closed(uv_handle_t* handle)
		{
			auto* self = static_cast<Child*>(handle->data);
			if (--self->closing) return;
			std::unique_ptr<Child> child(self);
			self->owner.running = nullptr;
			HttpResponse result;
			result.status = self->failed ? 502 : self->status;
			if (result.status == 200) result.bytes = std::make_shared<std::string const>(std::move(self->data));
			self->reply(std::move(result));
		}

		void finish_pipe()
		{
			auto* handle = reinterpret_cast<uv_handle_t*>(&pipe);
			if (!uv_is_closing(handle)) uv_close(handle, closed);
		}

		void abort()
		{
			if (!exited && !failed) uv_process_kill(&process, SIGKILL);
			failed = true;
			finish_pipe();
		}

		void start(std::string const& script)
		{
			auto both = uv_stdio_flags(UV_CREATE_PIPE | UV_READABLE_PIPE | UV_WRITABLE_PIPE);
			uv_stdio_container_t streams[4]{};
			streams[3].flags = both;
			streams[3].data.stream = reinterpret_cast<uv_stream_t*>(&pipe);
			char const* args[]{"/usr/bin/python3", "-I", "-B", script.c_str(), owner.directory.c_str(), nullptr};
			uv_process_options_t opts{};
			opts.file = args[0];
			opts.args = const_cast<char**>(args);
			opts.stdio = streams;
			opts.stdio_count = 4;
			opts.exit_cb = [](uv_process_t* process, std::int64_t code, int signal)
			{
				auto& child = *static_cast<Child*>(process->data);
				child.exited = true;
				if (!signal)
					child.status = code == 0 ? 200 :
					               code == 2 ? 401 :
					               code == 3 ? 409 :
					               code == 4 ? 503 :
					               code == 5 ? 499 :
					                           502;
				uv_close(reinterpret_cast<uv_handle_t*>(process), closed);
			};
			process.data = this;
			pipe.data = this;
			if (uv_spawn(&owner.loop, &process, &opts))
			{
				exited = true;
				status = 503;
				uv_close(reinterpret_cast<uv_handle_t*>(&process), closed);
				return finish_pipe();
			}
			auto* stream = reinterpret_cast<uv_stream_t*>(&pipe);
			if (uv_read_start(
					stream,
					[](uv_handle_t* handle, size_t, uv_buf_t* out)
					{
						auto& buf = static_cast<Child*>(handle->data)->buffer;
						*out = uv_buf_init(buf.data(), unsigned(buf.size()));
					},
					[](uv_stream_t* stream, ssize_t size, uv_buf_t const* bytes)
					{
						auto& child = *static_cast<Child*>(stream->data);
						if (size == UV_EOF) return child.finish_pipe();
						if (size < 0 || child.data.size() + size > (4u << 20)) return child.abort();
						child.data.append(bytes->base, size);
					}))
				return abort();
			write.data = this;
			auto buf = uv_buf_init(command.data(), unsigned(command.size()));
			if (uv_write(&write, stream, &buf, 1,
					[](uv_write_t* req, int status)
					{
						if (status) static_cast<Child*>(req->data)->abort();
					}))
				abort();
		}
	};

	Browser::Browser(uv_loop_t& reactor, std::string const& state) : loop(reactor), directory(state + "/overframe-web")
	{
	}

	void Browser::launch(std::uint64_t ticket, std::string command, Reply reply)
	{
		HttpResponse error;
		error.status = 429;
		if (running) return reply(std::move(error));
		std::array<char, 4096> file;
		auto size = file.size();
		error.status = 503;
		if (uv_exepath(file.data(), &size)) return reply(std::move(error));
		auto path = std::filesystem::path(file.data()).parent_path().parent_path() /
		            "share/retinue/games/warframe/overframe/window.py";
		auto child = std::unique_ptr<Child>(new Child{*this, ticket, std::move(reply), std::move(command) + "\n", {}});
		if (uv_pipe_init(&loop, &child->pipe, 0)) return child->reply(std::move(error));
		running = child.release();
		running->start(path.string());
	}
	void Browser::cancel(std::uint64_t ticket)
	{
		if (running && running->ticket == ticket) running->abort();
	}
	void Browser::stop()
	{
		if (running) running->abort();
	}
} // namespace retinue::service::overframe
