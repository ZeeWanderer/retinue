module;
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <variant>

export module retinue.connection;
export import retinue.operations;
export import retinue.loop;
import retinue.runtime;

export namespace retinue::service
{
	inline std::string endpoint()
	{
		if (auto* path = std::getenv("RETINUE_SERVICE_SOCKET"); path && *path) return path;
		return (session::runtime_root() / "service-v1.sock").string();
	}

	// A channel owns a single credit. The consumer issues the next operation
	// only after applying the previous result; a separate channel can still edit.
	class Connection
	{
		session::Fd stream_;
		std::uint64_t next_{};
		std::string output_, input_;
		std::array<char, 4> header_{};
		std::size_t offset_{};
		bool busy_{};
		std::uint32_t reply_limit_ = max_reply;
		explicit Connection(session::Fd stream) : stream_(std::move(stream)) {}

	public:
		static Result<Connection> connect(std::string const& path)
		{
			sockaddr_un address{};
			if (path.size() >= sizeof(address.sun_path) || !path.starts_with('/') || path.contains('\0'))
				return fail(Errc::invalid, "invalid service socket");
			address.sun_family = AF_UNIX;
			std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
			session::Fd stream(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
			if (stream.get() < 0 || ::connect(stream.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)))
				return fail(Errc::io, "connect service", errno);
			ucred peer{};
			socklen_t len = sizeof(peer);
			if (getsockopt(stream.get(), SOL_SOCKET, SO_PEERCRED, &peer, &len) || len != sizeof(peer) ||
				peer.uid != geteuid())
				return fail(Errc::invalid, "untrusted service peer");
			return Connection(std::move(stream));
		}

		Status begin(Operation operation)
		{
			if (busy_) return fail(Errc::invalid, "operation already active");
			auto* query = std::get_if<ReadDataset>(&operation);
			auto* watch = std::get_if<WatchPlayer>(&operation);
			auto* refresh = std::get_if<RefreshKnowledge>(&operation);
			bool player = (query && query->dataset == "player") || (watch && watch->view == WatchPlayer::View::full);
			reply_limit_ = player                              ? max_player_reply :
			               refresh && refresh->export_snapshot ? max_snapshot_reply :
			                                                     max_reply;
			output_ = frame(Request{++next_, std::move(operation)});
			if (output_.empty()) return fail(Errc::invalid, "oversized request");
			busy_ = true;
			return {};
		}

		session::Poll::Watch watch(session::Poll& poll) const
		{
			return poll.add(stream_.get(), !output_.empty());
		}

		Result<std::optional<Answer>> advance()
		{
			if (!busy_) return {};
			while (!output_.empty())
			{
				auto n = ::send(stream_.get(), output_.data() + offset_, output_.size() - offset_, MSG_NOSIGNAL);
				if (n < 0 && errno == EINTR) continue;
				if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return {};
				if (n <= 0) return fail(Errc::io, "write service request", n < 0 ? errno : 0);
				offset_ += n;
				if (offset_ == output_.size())
				{
					output_.clear();
					offset_ = 0;
				}
			}
			for (;;)
			{
				auto part = input_.empty() ? std::span<char>(header_) : std::span<char>(input_);
				auto n = ::recv(stream_.get(), part.data() + offset_, part.size() - offset_, 0);
				if (n < 0 && errno == EINTR) continue;
				if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return {};
				if (n <= 0) return fail(Errc::io, "read service response", n < 0 ? errno : 0);
				offset_ += n;
				if (offset_ != part.size()) continue;
				offset_ = 0;
				if (input_.empty())
				{
					auto bytes = payload_size(header_.data());
					if (!bytes || bytes > reply_limit_) return fail(Errc::invalid, "bad response size");
					input_.resize(bytes);
					continue;
				}
				auto reply = response(input_);
				input_.clear();
				busy_ = false;
				if (!reply) return std::unexpected(reply.error());
				if (reply->id != next_) return fail(Errc::decode, "unexpected reply identity");
				return std::optional<Answer>{std::move(reply->result)};
			}
		}
	};
} // namespace retinue::service
