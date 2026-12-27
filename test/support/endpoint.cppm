module;
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <doctest/doctest.h>

export module retinue.test.endpoint;
import retinue.connection;

namespace test
{
	using namespace retinue;
	using namespace retinue::service;

	// Pump both ends of real, private sockets on the test thread. Leave replies
	// outstanding deliberately to test cancellation and independent progress.
	export struct Peer
	{
		session::Fd stream;
		std::optional<Request> request;
		std::string buffer;
		bool closed{};

		void receive()
		{
			if (closed) return;
			char bytes[4096];
			auto n = ::recv(stream.get(), bytes, sizeof(bytes), MSG_DONTWAIT);
			if (n == 0) closed = true;
			if (n <= 0) return;
			buffer.append(bytes, n);
			if (buffer.size() < 4 || buffer.size() < 4 + payload_size(buffer.data())) return;
			REQUIRE_FALSE(request);
			auto decoded = service::request(std::string_view(buffer).substr(4));
			REQUIRE(decoded.has_value());
			request = std::move(*decoded);
			buffer.clear();
		}
		template <class T>
		T const& as() const
		{
			return std::get<T>(request->operation);
		}
		void send(Answer reply)
		{
			auto wire = frame(Response{request->id, std::move(reply)});
			REQUIRE_FALSE(wire.empty());
			REQUIRE(::send(stream.get(), wire.data(), wire.size(), MSG_NOSIGNAL) == ssize_t(wire.size()));
			request.reset();
		}
		void drop()
		{
			stream = session::Fd{};
			closed = true;
		}
	};

	export struct Endpoint
	{
		std::string directory;
		std::string path;
		std::optional<std::string> original;
		session::Fd server;
		session::Poll poll;
		std::list<Peer> peers;

		Endpoint()
		{
			directory = (std::filesystem::temp_directory_path() / "peer-XXXXXX").string();
			REQUIRE(::mkdtemp(directory.data()));
			path = directory + "/private";
			server = session::Fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
			REQUIRE(server.get() >= 0);
			sockaddr_un address{};
			REQUIRE(path.size() < sizeof(address.sun_path));
			address.sun_family = AF_UNIX;
			std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
			REQUIRE(::bind(server.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
			REQUIRE(::listen(server.get(), 32) == 0);
			if (auto* socket = std::getenv("RETINUE_SERVICE_SOCKET")) original = socket;
			REQUIRE(::setenv("RETINUE_SERVICE_SOCKET", path.c_str(), 1) == 0);
		}
		~Endpoint()
		{
			if (original) ::setenv("RETINUE_SERVICE_SOCKET", original->c_str(), 1);
			else ::unsetenv("RETINUE_SERVICE_SOCKET");
			::unlink(path.c_str());
			::rmdir(directory.c_str());
		}

		void receive()
		{
			for (;;)
			{
				auto fd = ::accept4(server.get(), nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
				if (fd < 0) break;
				peers.push_back({session::Fd(fd), {}, {}});
			}
			for (auto& peer : peers) peer.receive();
		}
		template <class T>
		Peer& next(this auto& self)
		{
			for (int i = 0; i < 12; ++i)
			{
				self.pump();
				for (auto& p : self.peers)
					if (!p.closed && p.request && std::holds_alternative<T>(p.request->operation)) return p;
			}
			FAIL("Expected service request was never sent");
			std::abort();
		}
	};
} // namespace test
