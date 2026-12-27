module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <uv.h>
#include <libwebsockets.h>
#include <yyjson.h>

module retinue.daemon.poe2.service;
import retinue.operations;
import retinue.daemon.reads;

namespace retinue::service::exile
{
	namespace
	{
		using Ticket = std::uint64_t;

		int port_for(bool managed)
		{
			auto* test = managed ? nullptr : std::getenv("RETINUE_TEST_LISTINGS_PORT");
			if (!test) return 37282;
			int port{};
			auto end = test + std::strlen(test);
			auto [next, err] = std::from_chars(test, end, port);
			return err == std::errc{} && next == end && port > 0 && port <= 65535 ? port : 0;
		}

		bool extension(std::string_view origin)
		{
			constexpr std::string_view chrome = "chrome-extension://", firefox = "moz-extension://";
			if (origin.starts_with(chrome))
			{
				origin.remove_prefix(chrome.size());
				return origin.size() == 32 && origin.find_first_not_of("abcdefghijklmnop") == origin.npos;
			}
			if (!origin.starts_with(firefox)) return false;
			origin.remove_prefix(firefox.size());
			if (origin.size() != 36) return false;
			for (unsigned i = 0; i < origin.size(); ++i)
			{
				if (i == 8 || i == 13 || i == 18 || i == 23)
				{
					if (origin[i] != '-') return false;
				}
				else if (!std::string_view("0123456789abcdefABCDEF").contains(origin[i])) return false;
			}
			return true;
		}

		std::string header(lws* connection, lws_token_indexes token)
		{
			std::array<char, 128> bytes;
			int size = lws_hdr_copy(connection, bytes.data(), bytes.size(), token);
			if (size <= 0 || lws_hdr_fragment_length(connection, token, 0) != size) return {};
			return {bytes.data(), std::size_t(size)};
		}

		struct Client
		{
			std::uint64_t registration;
			unsigned used;
			bool ready, sent;
			char data[128];
		};
	} // namespace

	struct Listings::State
	{
		Cursor cursor;
		Publish send;
		std::map<Ticket, WatchLiveSearches> watchers;
		std::vector<std::string> keys;
		std::deque<LiveSearches::Batch> batches;
		std::uint64_t registration{};
		void* loop{};
		int port{};
		std::string host;
		lws_context* context{};

		State(std::uint64_t epoch, Publish publish) : cursor{epoch, 0}, send(std::move(publish)) {}

		LiveSearches read(Cursor after) const
		{
			LiveSearches reply{cursor, !keys.empty(), false, {}};
			if (!after.epoch) return reply;
			if (after.epoch != cursor.epoch || after.revision > cursor.revision ||
				cursor.revision - after.revision > batches.size())
			{
				reply.gap = true;
				return reply;
			}
			auto count = cursor.revision - after.revision;
			reply.batches.assign(batches.end() - std::ptrdiff_t(count), batches.end());
			return reply;
		}

		void notify()
		{
			for (auto& [id, watch] : std::exchange(watchers, {})) send(id, read(watch.applied));
		}

		bool accept(Client const& client)
		{
			if (client.registration != registration || keys.empty()) return false;
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(client.data, client.used, 0), yyjson_doc_free);
			if (!doc) return false;
			auto* root = yyjson_doc_get_root(doc.get());
			auto* key = yyjson_obj_get(root, "key");
			auto* count = yyjson_obj_get(root, "count");
			if (yyjson_obj_size(root) != 2 || !yyjson_is_str(key) || yyjson_get_len(key) != 64 ||
				!yyjson_is_uint(count) || yyjson_get_uint(count) > 100)
				return false;
			std::string value(yyjson_get_str(key), 64);
			if (!std::ranges::binary_search(keys, value)) return false;
			auto n = unsigned(yyjson_get_uint(count));
			if (n)
			{
				if (batches.size() == 128) batches.pop_front();
				batches.push_back({std::move(value), n});
				++cursor.revision;
				notify();
			}
			return true;
		}

		static int callback(lws* connection, lws_callback_reasons reason, void* data, void* in, std::size_t length)
		{
			auto* client = static_cast<Client*>(data);
			auto owner = [&]() -> State&
			{
				return *static_cast<State*>(lws_context_user(lws_get_context(connection)));
			};
			switch (reason)
			{
			case LWS_CALLBACK_HTTP:
			case LWS_CALLBACK_TIMER: return -1;
			case LWS_CALLBACK_FILTER_PROTOCOL_CONNECTION:
				return owner().keys.empty() || header(connection, WSI_TOKEN_HOST) != owner().host ||
				       header(connection, WSI_TOKEN_GET_URI) != "/retinue/poe2/listings" ||
				       lws_hdr_total_length(connection, WSI_TOKEN_HTTP_URI_ARGS) ||
				       !extension(header(connection, WSI_TOKEN_ORIGIN));
			case LWS_CALLBACK_ESTABLISHED:
				*client = {owner().registration, 0, false, false, {}};
				lws_set_timer_usecs(connection, 1000000);
				return 0;
			case LWS_CALLBACK_RECEIVE:
				if (client->ready || lws_frame_is_binary(connection) || length > sizeof(client->data) - client->used)
					return -1;
				if (length) std::memcpy(client->data + client->used, in, length);
				client->used += unsigned(length);
				if (!lws_is_final_fragment(connection) || lws_remaining_packet_payload(connection)) return 0;
				if (!owner().accept(*client)) return -1;
				client->ready = true;
				lws_callback_on_writable(connection);
				return 0;
			case LWS_CALLBACK_SERVER_WRITEABLE:
			{
				if (!client->ready || client->sent) return 0;
				client->sent = true;
				unsigned char packet[LWS_PRE + 2]{};
				packet[LWS_PRE] = 'o';
				packet[LWS_PRE + 1] = 'k';
				return lws_write(connection, packet + LWS_PRE, 2, LWS_WRITE_TEXT) == 2 ? 0 : -1;
			}
			default: return 0;
			}
		}

		bool listen()
		{
			if (!port) return false;
			static const lws_protocols protocols[] = {{"listings", callback, sizeof(Client), 128, 0, nullptr, 0}, {}};
			lws_context_creation_info info{};
			info.port = port;
			info.iface = "127.0.0.1";
			info.protocols = protocols;
			info.user = this;
			info.uid = info.gid = -1;
			info.fd_limit_per_thread = 24;
			info.max_http_header_pool = 16;
			info.max_http_header_data = 4096;
			info.timeout_secs = 2;
			info.timeout_secs_ah_idle = 2;
			info.options = LWS_SERVER_OPTION_LIBUV | LWS_SERVER_OPTION_DISABLE_IPV6 | LWS_SERVER_OPTION_VALIDATE_UTF8 |
			               LWS_SERVER_OPTION_FAIL_UPON_UNABLE_TO_BIND;
			info.foreign_loops = &loop;
			// A foreign libuv loop may still own closing handles even on bind
			// failure. LWS clears this slot only after the last close callback.
			info.pcontext = &context;
			context = lws_create_context(&info);
			return context && !lws_context_is_being_destroyed(context);
		}
	};

	Listings::Listings(std::uint64_t epoch, Publish send) : state_(std::make_unique<State>(epoch, std::move(send))) {}
	Listings::~Listings() = default;

	void Listings::start(uv_loop_t& loop, bool managed)
	{
		state_->loop = &loop;
		state_->port = port_for(managed);
		state_->host = "127.0.0.1:" + std::to_string(state_->port);
	}

	Answer Listings::set(SetLiveSearches op)
	{
		auto& s = *state_;
		if (op.keys == s.keys) return s.read({});
		if (s.keys.empty())
		{
			if (s.context) return std::unexpected(Fault::busy);
			if (!s.listen()) return std::unexpected(Fault::provider);
		}
		s.keys = std::move(op.keys);
		s.batches.clear();
		s.registration = ++s.cursor.revision;
		if (s.keys.empty()) lws_context_destroy(s.context);
		s.notify();
		return s.read({});
	}
	void Listings::watch(Ticket id, WatchLiveSearches watch)
	{
		auto& s = *state_;
		if (watch.applied == s.cursor) s.watchers.emplace(id, watch);
		else s.send(id, s.read(watch.applied));
	}
	void Listings::cancel(Ticket id)
	{
		state_->watchers.erase(id);
	}
	void Listings::withdraw()
	{
		if (!state_->keys.empty()) (void)set({});
	}
	void Listings::stop()
	{
		state_->watchers.clear();
		withdraw();
	}
} // namespace retinue::service::exile
