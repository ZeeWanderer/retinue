module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <curl/curl.h>
#include <uv.h>

module retinue.daemon.http;

namespace retinue::service
{
	std::string HttpResponse::failure() const
	{
		if (!transport_error.empty()) return transport_error;
		if (status == 200) return {};
		if (!status) return issued ? "No HTTP response" : "Request not admitted";
		auto reason = "HTTP " + std::to_string(status);
		if (retry_seconds) reason += "; retry after " + std::to_string(retry_seconds) + " s";
		return reason;
	}

	namespace
	{
		// The multi handle owns the handshake. After upgrade libuv drives the
		// socket while the easy handle stays attached.
		class Stream : public std::enable_shared_from_this<Stream>
		{
			struct Frame
			{
				std::string bytes;
				unsigned kind;
				std::size_t offset{};
			};
			CURLM* multi_{};
			uv_loop_t* loop_{};
			uv_poll_t* socket_{};
			curl_slist* headers_{};
			std::string protocol_, partial_;
			std::deque<Frame> queue_;
			Http::Receive receive_;
			std::move_only_function<void()> retire_;

			void fail_stream()
			{
				if (!multi_) return;
				retire_();
				receive_(Http::Event::closed, {});
			}

			bool watch()
			{
				if (!socket_) return false;
				auto flags = UV_READABLE | (queue_.empty() ? 0 : UV_WRITABLE);
				return !uv_poll_start(socket_, flags,
					[](uv_poll_t* poll, int status, int events)
					{
						auto self = static_cast<Stream*>(poll->data)->shared_from_this();
						if (status || ((events & UV_WRITABLE) && !self->flush()) ||
							((events & UV_READABLE) && !self->read()))
							self->fail_stream();
					});
			}

			bool flush()
			{
				while (!queue_.empty())
				{
					auto& frame = queue_.front();
					auto left = frame.bytes.size() - frame.offset;
					std::size_t sent{};
					auto rc = curl_ws_send(handle, frame.bytes.data() + frame.offset, left, &sent, 0, frame.kind);
					if (sent > left) return false;
					frame.offset += sent;
					if (rc == CURLE_AGAIN) break;
					if (rc != CURLE_OK || !sent) return false;
					if (sent == left) queue_.pop_front();
				}
				return watch();
			}

			bool read()
			{
				// A presence stream is low traffic. Cap even empty frames so one
				// connection cannot monopolize an entire reactor turn.
				std::array<char, 8192> buffer;
				for (unsigned i = 0; i < 256 && socket_; ++i)
				{
					std::size_t size{};
					curl_ws_frame const* frame{};
					auto rc = curl_ws_recv(handle, buffer.data(), buffer.size(), &size, &frame);
					if (rc == CURLE_AGAIN) return true;
					if (rc != CURLE_OK || !frame || (frame->flags & (CURLWS_CLOSE | CURLWS_BINARY))) return false;
					if (frame->flags & CURLWS_PONG)
					{
						if (!frame->bytesleft) receive_(Http::Event::pong, {});
						continue;
					}
					if (!(frame->flags & CURLWS_TEXT)) continue;
					if (partial_.size() + size > 65536) return false;
					partial_.append(buffer.data(), size);
					if (!frame->bytesleft && !(frame->flags & CURLWS_CONT))
					{
						receive_(Http::Event::text, partial_);
						partial_.clear();
					}
				}
				return !socket_;
			}

		public:
			CURL* handle = curl_easy_init();

			Stream(uv_loop_t* loop, std::string const& protocol, Http::Receive callback,
				std::move_only_function<void()> retire)
				: loop_(loop), protocol_(protocol), receive_(std::move(callback)), retire_(std::move(retire))
			{
			}
			~Stream()
			{
				close();
				if (handle) curl_easy_cleanup(handle);
				curl_slist_free_all(headers_);
			}

			bool start(CURLM* multi, std::string const& url)
			{
				if (!handle || protocol_.empty() || protocol_.size() > 64 ||
					protocol_.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
						std::string::npos)
					return false;
				headers_ = curl_slist_append(nullptr, ("Sec-WebSocket-Protocol: " + protocol_).c_str());
				if (!headers_ || curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers_) ||
					curl_easy_setopt(handle, CURLOPT_URL, url.c_str()) ||
					curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "wss,ws") ||
					curl_easy_setopt(handle, CURLOPT_CONNECT_ONLY, 2L) ||
					curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L) ||
					curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, 10000L) ||
					curl_easy_setopt(handle, CURLOPT_USERAGENT, "Retinue/" RETINUE_VERSION) ||
					curl_easy_setopt(
						handle, CURLOPT_WRITEFUNCTION,
						+[](char*, std::size_t, std::size_t, void*) -> std::size_t { return CURL_WRITEFUNC_ERROR; }) ||
					curl_multi_add_handle(multi, handle) != CURLM_OK)
					return false;
				multi_ = multi;
				return true;
			}

			void connected(CURLcode result)
			{
				curl_socket_t fd = CURL_SOCKET_BAD;
				long status{};
				curl_header* protocol{};
				if (result != CURLE_OK || curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status) || status != 101 ||
					curl_easy_header(handle, "Sec-WebSocket-Protocol", 0, CURLH_HEADER | CURLH_1XX, -1, &protocol) !=
						CURLHE_OK ||
					protocol_ != protocol->value || curl_easy_getinfo(handle, CURLINFO_ACTIVESOCKET, &fd) ||
					fd == CURL_SOCKET_BAD)
					return fail_stream();
				auto poll = std::make_unique<uv_poll_t>();
				if (uv_poll_init_socket(loop_, poll.get(), fd)) return fail_stream();
				socket_ = poll.release();
				socket_->data = this;
				if (!watch()) return fail_stream();
				receive_(Http::Event::opened, {});
				if (socket_ && !read()) fail_stream();
			}

			bool transmit(std::string text, bool ping)
			{
				if (!socket_ || queue_.size() >= 8 || text.empty() || text.size() > (ping ? 125 : 16384)) return false;
				queue_.push_back({std::move(text), unsigned(ping ? CURLWS_PING : CURLWS_TEXT)});
				return watch();
			}

			void close()
			{
				if (auto* poll = std::exchange(socket_, nullptr))
				{
					uv_poll_stop(poll);
					uv_close(reinterpret_cast<uv_handle_t*>(poll),
						[](uv_handle_t* h) { delete reinterpret_cast<uv_poll_t*>(h); });
				}
				if (auto* owner = std::exchange(multi_, nullptr)) curl_multi_remove_handle(owner, handle);
			}
		};

		struct Runtime
		{
			bool initialized = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
			~Runtime()
			{
				if (initialized) curl_global_cleanup();
			}
		};

		std::string_view header(CURL* handle, char const* name)
		{
			curl_header* result{};
			if (curl_easy_header(handle, name, 0, CURLH_HEADER, -1, &result) == CURLHE_OK) return result->value;
			return {};
		}
		std::optional<unsigned> seconds(std::string_view value)
		{
			if (value.empty()) return {};
			unsigned n{};
			auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), n);
			if (error != std::errc{} || (end != value.data() + value.size() && *end != ',' && *end != ' ')) return {};
			return n;
		}
		std::string_view pop(std::string_view& input, char separator)
		{
			auto token = input.substr(0, input.find(separator));
			input.remove_prefix(token.size() + (token.size() < input.size()));
			while (token.starts_with(' ')) token.remove_prefix(1);
			while (token.ends_with(' ')) token.remove_suffix(1);
			return token;
		}

		void trade_limits(CURL* handle, HttpResponse& response)
		{
			auto policy = header(handle, "x-rate-limit-policy");
			if (policy.size() <= 128) response.policy = policy;
			auto rules = header(handle, "x-rate-limit-rules");
			while (!rules.empty() && response.limits.size() < 16)
			{
				auto id = pop(rules, ',');
				if (id.empty() || id.size() > 64) continue;
				auto name = "x-rate-limit-" + std::string(id);
				auto definition = header(handle, name.c_str());
				auto state = header(handle, (name + "-state").c_str());
				while (!definition.empty() && response.limits.size() < 16)
				{
					auto rule = pop(definition, ',');
					auto maximum = seconds(pop(rule, ':')).value_or(0);
					auto period = seconds(pop(rule, ':')).value_or(0);
					if (!period || period > 86400 || !maximum) continue;
					auto remaining = state;
					while (!remaining.empty())
					{
						auto entry = pop(remaining, ',');
						auto count = seconds(pop(entry, ':'));
						auto span = seconds(pop(entry, ':'));
						auto blocked = seconds(entry);
						if (count && span == period && blocked)
						{
							response.limits.push_back({*count, maximum, period, std::min(*blocked, 86400u)});
							break;
						}
					}
				}
			}
		}
		std::optional<unsigned> freshness(CURL* handle)
		{
			auto directives = header(handle, "cache-control");
			if (directives.contains("no-cache") || directives.contains("no-store")) return 0;
			auto pos = directives.find("max-age=");
			if (pos == std::string_view::npos) return {};
			auto limit = seconds(directives.substr(pos + 8));
			if (!limit) return {};
			auto age = seconds(header(handle, "age")).value_or(0);
			return *limit - std::min(*limit, age);
		}

		struct Pending
		{
			PublicRead read;
			Http::Callback done;
			std::uint64_t expires;
			struct Private
			{
				PrivateCall::Method method;
				std::vector<std::string> headers;
			};
			std::optional<Private> scoped;
		};

		struct Download
		{
			std::string payload;
			curl_slist* headers{};
			std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle{curl_easy_init(), curl_easy_cleanup};
			~Download()
			{
				handle.reset();
				curl_slist_free_all(headers);
			}

			Provider provider{};
			PublicRead::Priority priority{};
			std::size_t limit{};
			std::string bytes;
			Http::Callback done;
			bool scoped{};

			bool append_header(char const* field)
			{
				auto* list = curl_slist_append(headers, field);
				if (!list) return false;
				headers = list;
				return true;
			}

			static std::size_t append(char* data, std::size_t size, std::size_t count, void* opaque)
			{
				auto& request = *static_cast<Download*>(opaque);
				if (size != 1 || count > request.limit - request.bytes.size()) return CURL_WRITEFUNC_ERROR;
				request.bytes.append(data, count);
				return count;
			}
		};
	} // namespace

	struct Http::State
	{
		CURLM* multi{};
		uv_timer_t timer{};
		uv_timer_t admission{};
		Ticket next{};
		std::map<Ticket, Pending> pending;
		struct Quota
		{
			std::uint64_t next{};
			unsigned concurrent{};
		};
		std::map<Provider, Quota> quotas;
		std::size_t reserved{}, background_bytes{};
		unsigned background_count{};
		bool stopping{};
		std::map<Ticket, Download> active;
		std::map<Ticket, std::shared_ptr<Stream>> streams;

		bool detach(Ticket id)
		{
			auto stream = streams.extract(id);
			if (!stream) return false;
			stream.mapped()->close();
			return true;
		}

		static constexpr std::size_t capacity = 64u << 20;
		static constexpr std::size_t max_body = 32u << 20;
		static constexpr unsigned max_transfers = 16;

		bool fits(PublicRead const& read) const
		{
			if (active.size() >= max_transfers || read.limit > capacity - reserved) return false;
			// Background downloads must leave room for at least one foreground
			// transfer, even when that request has not reached the reactor yet.
			if (read.priority == PublicRead::Priority::foreground) return true;
			return background_count < max_transfers - 1 && background_bytes + read.limit <= capacity - max_body;
		}

		static unsigned concurrency(Provider provider)
		{
			switch (provider)
			{
			case Provider::wf_market:
			case Provider::poe_trade: return 1;
			default: return 4;
			}
		}

		void wake(std::uint64_t delay = 0)
		{
			if (stopping) return;
			uv_timer_start(&admission, [](uv_timer_t* timer) { static_cast<State*>(timer->data)->issue(); }, delay, 0);
		}

		bool begin(Download& request, Pending& pending_read)
		{
			auto& read = pending_read.read;
			request.limit = read.limit;
			request.provider = read.provider;
			request.priority = read.priority;
			auto* easy = request.handle.get();
			if (!easy) return false;
			if (auto& scope = pending_read.scoped)
			{
				request.scoped = true;
				// A private transfer cannot inherit or return a connection to
				// the public pool, or be replayed on a stale reused connection.
				if (curl_easy_setopt(easy, CURLOPT_FRESH_CONNECT, 1L) ||
					curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, 1L) ||
					curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L) ||
					curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, long(CURL_HTTP_VERSION_1_1)))
					return false;
				for (auto& header : scope->headers)
					if (!request.append_header(header.c_str())) return false;
				using enum PrivateCall::Method;
				if (scope->method == patch && curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, "PATCH")) return false;
				if (scope->method == remove && curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, "DELETE")) return false;
			}
			if (read.json)
			{
				request.payload = std::move(*read.json);
				if (!request.append_header("Content-Type: application/json") ||
					curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(request.payload.size())) ||
					curl_easy_setopt(easy, CURLOPT_POSTFIELDS, request.payload.data()))
					return false;
			}
			if (request.headers && curl_easy_setopt(easy, CURLOPT_HTTPHEADER, request.headers)) return false;
			return !curl_easy_setopt(easy, CURLOPT_URL, read.url.c_str()) &&
			       !curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "https,http") &&
			       !curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L) &&
			       !curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, 4000L) &&
			       !curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, 10000L) &&
			       !curl_easy_setopt(easy, CURLOPT_MAXFILESIZE_LARGE, curl_off_t(request.limit)) &&
			       !curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "") &&
			       !curl_easy_setopt(easy, CURLOPT_USERAGENT, "Retinue/" RETINUE_VERSION) &&
			       !curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, &Download::append) &&
			       !curl_easy_setopt(easy, CURLOPT_WRITEDATA, &request) &&
			       curl_multi_add_handle(multi, easy) == CURLM_OK;
		}

		void issue()
		{
			auto now = uv_now(timer.loop);
			std::uint64_t due = UINT64_MAX;
			for (auto it = pending.begin(); it != pending.end();)
			{
				auto id = it->first;
				auto& task = it->second;
				auto& read = task.read;
				auto& quota = quotas[read.provider];
				if (now >= task.expires)
				{
					auto done = std::move(task.done);
					pending.erase(it);
					HttpResponse response;
					response.transport_error = "Request expired in the HTTP queue";
					done(std::move(response));
					return wake();
				}
				if (quota.next > now || quota.concurrent >= concurrency(read.provider) || !fits(read))
				{
					due = std::min(due, task.expires);
					if (quota.next > now) due = std::min(due, quota.next);
					++it;
					continue;
				}
				auto& transfer = active[id];
				if (!begin(transfer, task))
				{
					active.erase(id);
					auto done = std::move(task.done);
					pending.erase(it);
					HttpResponse response;
					response.transport_error = "Could not start HTTP transfer";
					done(std::move(response));
					return wake();
				}
				++quota.concurrent;
				reserved += read.limit;
				if (read.priority == PublicRead::Priority::background)
				{
					++background_count;
					background_bytes += read.limit;
				}
				if (read.provider == Provider::wf_market) quota.next = now + 350;
				transfer.done = std::move(task.done);
				it = pending.erase(it);
			}
			if (due != UINT64_MAX) wake(due - now);
		}

		void release(Download& transfer)
		{
			curl_multi_remove_handle(multi, transfer.handle.get());
			reserved -= transfer.limit;
			if (transfer.priority == PublicRead::Priority::background)
			{
				--background_count;
				background_bytes -= transfer.limit;
			}
			--quotas[transfer.provider].concurrent;
		}

		static int watch(CURL*, curl_socket_t fd, int what, void* data, void* context)
		{
			auto& self = *static_cast<State*>(data);
			auto* handle = static_cast<uv_poll_t*>(context);
			if (what == CURL_POLL_REMOVE)
			{
				if (handle)
				{
					uv_poll_stop(handle);
					curl_multi_assign(self.multi, fd, nullptr);
					uv_close(reinterpret_cast<uv_handle_t*>(handle),
						[](uv_handle_t* h) { delete reinterpret_cast<uv_poll_t*>(h); });
				}
				return 0;
			}
			if (!handle)
			{
				handle = new uv_poll_t{};
				if (uv_poll_init_socket(self.timer.loop, handle, fd))
				{
					delete handle;
					return -1;
				}
				handle->data = &self;
				if (curl_multi_assign(self.multi, fd, handle) != CURLM_OK)
				{
					uv_close(reinterpret_cast<uv_handle_t*>(handle),
						[](uv_handle_t* h) { delete reinterpret_cast<uv_poll_t*>(h); });
					return -1;
				}
			}
			if (what == CURL_POLL_NONE) return uv_poll_stop(handle) ? -1 : 0;
			int events = (what & CURL_POLL_IN ? UV_READABLE : 0) | (what & CURL_POLL_OUT ? UV_WRITABLE : 0);
			return uv_poll_start(handle, events,
					   [](uv_poll_t* handle, int status, int events)
					   {
						   auto& self = *static_cast<State*>(handle->data);
						   uv_os_fd_t fd{};
						   if (uv_fileno(reinterpret_cast<uv_handle_t*>(handle), &fd)) return;
						   auto mask = (events & UV_READABLE ? CURL_CSELECT_IN : 0) |
						               (events & UV_WRITABLE ? CURL_CSELECT_OUT : 0);
						   self.drive(fd, status ? CURL_CSELECT_ERR : mask);
					   }) ?
			           -1 :
			           0;
		}

		static int schedule(CURLM*, long delay, void* data)
		{
			auto& timer = static_cast<State*>(data)->timer;
			if (delay < 0) return uv_timer_stop(&timer) ? -1 : 0;
			// Even a zero timeout is a later loop turn, never a recursive curl call.
			return uv_timer_start(
					   &timer, [](uv_timer_t* t) { static_cast<State*>(t->data)->drive(CURL_SOCKET_TIMEOUT, 0); },
					   std::uint64_t(delay), 0) ?
			           -1 :
			           0;
		}

		void drive(curl_socket_t fd, int events)
		{
			int running{};
			if (curl_multi_socket_action(multi, fd, events, &running) != CURLM_OK)
			{
				auto sockets = streams;
				for (auto& [id, stream] : sockets)
					if (streams.contains(id)) stream->connected(CURLE_FAILED_INIT);
				auto failed = std::exchange(active, {});
				for (auto& [_, request] : failed) release(request);
				wake();
				for (auto& [_, request] : failed)
				{
					HttpResponse response;
					response.issued = true;
					response.transport_error = "HTTP transfer loop failed";
					request.done(std::move(response));
				}
				return;
			}
			int remaining{};
			while (auto* message = curl_multi_info_read(multi, &remaining))
			{
				if (message->msg != CURLMSG_DONE) continue;
				auto* easy = message->easy_handle;
				auto it =
					std::ranges::find_if(active, [easy](auto& entry) { return entry.second.handle.get() == easy; });
				if (it == active.end())
				{
					auto match =
						std::ranges::find_if(streams, [easy](auto& entry) { return entry.second->handle == easy; });
					if (match != streams.end())
					{
						auto stream = match->second;
						stream->connected(message->data.result);
					}
					continue;
				}
				auto& request = it->second;
				HttpResponse response;
				response.issued = true;
				if (message->data.result == CURLE_OK)
				{
					curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &response.status);
					curl_off_t retry{};
					curl_easy_getinfo(easy, CURLINFO_RETRY_AFTER, &retry);
					response.retry_seconds = unsigned(std::clamp<curl_off_t>(retry, 0, 86400));
					response.fresh_seconds = freshness(easy);
					if (request.provider == Provider::poe_trade) trade_limits(easy, response);
					if (request.scoped) response.authorization = header(easy, "authorization");
					response.bytes = std::make_shared<std::string const>(std::move(request.bytes));
				}
				else
				{
					auto code = message->data.result;
					auto reason = code == CURLE_WRITE_ERROR || code == CURLE_FILESIZE_EXCEEDED ?
					                  "Response exceeds size limit" :
					                  curl_easy_strerror(code);
					response.transport_error = "curl " + std::to_string(code) + ": " + reason;
					long status{};
					if (curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status) == CURLE_OK && status)
						response.transport_error += " (HTTP " + std::to_string(status) + ")";
				}
				auto done = std::move(request.done);
				auto& quota = quotas[request.provider];
				if (response.retry_seconds || response.status == 429)
				{
					std::uint64_t delay = 1000ULL * std::max(response.retry_seconds, 10u);
					quota.next = std::max(quota.next, uv_now(timer.loop) + delay);
				}
				release(request);
				active.erase(it);
				wake();
				done(std::move(response));
			}
		}
	};

	Http::Http() = default;
	Http::~Http() = default;

	bool Http::start(uv_loop_t& loop)
	{
		static Runtime runtime;
		if (!runtime.initialized || !(curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_ASYNCHDNS))
			return false;
		auto s = std::make_unique<State>();
		if (uv_timer_init(&loop, &s->timer)) return false;
		state_ = std::move(s);
		state_->timer.data = state_.get();
		if (uv_timer_init(&loop, &state_->admission)) return false;
		state_->admission.data = state_.get();
		auto* multi = state_->multi = curl_multi_init();
		return multi && curl_multi_setopt(multi, CURLMOPT_SOCKETFUNCTION, &State::watch) == CURLM_OK &&
		       curl_multi_setopt(multi, CURLMOPT_SOCKETDATA, state_.get()) == CURLM_OK &&
		       curl_multi_setopt(multi, CURLMOPT_TIMERFUNCTION, &State::schedule) == CURLM_OK &&
		       curl_multi_setopt(multi, CURLMOPT_TIMERDATA, state_.get()) == CURLM_OK &&
		       curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 4L) == CURLM_OK;
	}

	Http::Ticket Http::read(PublicRead read, Callback done)
	{
		auto& s = *state_;
		if (s.stopping || !read.limit || read.limit > State::max_body || read.url.empty() ||
			(read.json && read.json->size() > (1u << 20)) || s.pending.size() >= 128)
			return 0;
		auto id = ++s.next;
		s.pending.emplace(id, Pending{std::move(read), std::move(done), uv_now(s.timer.loop) + 15000, {}});
		s.wake();
		return id;
	}

	Http::Ticket Http::send(PrivateCall call, Callback done)
	{
		using Method = PrivateCall::Method;
		if ((call.method == Method::post || call.method == Method::patch) != call.json.has_value()) return 0;
		if (!call.url.starts_with("https://") && !call.url.starts_with("http://127.0.0.1:")) return 0;
		for (auto& header : call.headers)
			if (header.empty() || header.size() > 16384 || header.contains('\0') ||
				header.find_first_of("\r\n") != std::string::npos)
				return 0;
		auto id = read({call.provider, std::move(call.url), call.limit, std::move(call.json)}, std::move(done));
		if (id) state_->pending.find(id)->second.scoped.emplace(call.method, std::move(call.headers));
		return id;
	}

	Http::Ticket Http::connect(std::string const& url, std::string const& protocol, Receive callback)
	{
		auto& s = *state_;
		if (s.stopping || s.streams.size() >= 4 || (!url.starts_with("wss://") && !url.starts_with("ws://127.0.0.1:")))
			return 0;
		auto id = ++s.next;
		auto stream = std::make_shared<Stream>(s.timer.loop, protocol, std::move(callback), [&s, id] { s.detach(id); });
		if (!stream->start(s.multi, url)) return 0;
		s.streams.emplace(id, std::move(stream));
		return id;
	}

	bool Http::transmit(Ticket id, std::string text, bool ping)
	{
		auto found = state_->streams.find(id);
		return found != state_->streams.end() && found->second->transmit(std::move(text), ping);
	}

	Http::Load Http::load() const
	{
		return {unsigned(state_->pending.size()), unsigned(state_->active.size())};
	}

	std::uint64_t Http::delay(Provider provider) const
	{
		auto& s = *state_;
		auto now = uv_now(s.timer.loop);
		auto it = s.quotas.find(provider);
		return it != s.quotas.end() && it->second.next > now ? it->second.next - now : 0;
	}

	void Http::cancel(Ticket id)
	{
		if (!id) return;
		auto& s = *state_;
		if (s.detach(id)) return;
		if (s.pending.erase(id)) return;
		auto it = s.active.find(id);
		if (it == s.active.end()) return;
		s.release(it->second);
		s.active.erase(it);
		s.wake();
	}

	void Http::stop()
	{
		if (!state_) return;
		auto& s = *state_;
		s.stopping = true;
		s.pending.clear();
		if (s.admission.data) uv_close(reinterpret_cast<uv_handle_t*>(&s.admission), nullptr);
		while (!s.active.empty()) cancel(s.active.begin()->first);
		while (!s.streams.empty()) cancel(s.streams.begin()->first);
		if (s.multi) curl_multi_cleanup(s.multi);
		uv_close(reinterpret_cast<uv_handle_t*>(&s.timer), nullptr);
	}
} // namespace retinue::service
