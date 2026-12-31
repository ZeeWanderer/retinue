module;
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <uv.h>

export module retinue.daemon.http;

export namespace retinue::service
{
	enum class Provider
	{
		wf_world,
		wf_exports,
		wf_community,
		wf_market,
		wf_artwork,
		wf_overframe,
		poe_artwork,
		poe_trade,
		poe_catalog,
		poe_estimate,
		poe_prices
	};
	struct PublicRead
	{
		enum class Priority
		{
			foreground,
			background
		};
		Provider provider;
		std::string url;
		std::size_t limit;
		std::optional<std::string> json{};
		Priority priority = Priority::foreground;
	};

	struct PrivateCall
	{
		enum class Method
		{
			get,
			post,
			patch,
			remove
		};
		Provider provider;
		std::string url;
		std::size_t limit;
		Method method;
		std::optional<std::string> json;
		std::vector<std::string> headers;
	};

	struct HttpResponse
	{
		long status{};
		std::shared_ptr<std::string const> bytes;
		std::string const& body() const
		{
			static const std::string empty;
			return bytes ? *bytes : empty;
		}
		std::optional<unsigned> fresh_seconds;
		unsigned retry_seconds{};
		bool issued{};
		std::string authorization;
		struct Limit
		{
			unsigned count, maximum, period, blocked;
		};
		std::string policy;
		std::vector<Limit> limits;
		std::string transport_error{};

		// No request headers, URLs, error buffers or response text.
		std::string failure() const;
	};

	// One reactor and one set of mutually shareable connections. No auth material
	// or client-supplied URLs belong to the public data transport.
	class Http
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Ticket = std::uint64_t;
		using Callback = std::move_only_function<void(HttpResponse)>;
		enum class Event
		{
			opened,
			text,
			pong,
			closed
		};
		using Receive = std::move_only_function<void(Event, std::string_view)>;
		Http();
		~Http();
		bool start(uv_loop_t&);
		// No callback is invoked inline. An admitted transfer is either
		// delivered once, or cancelled by its owner or generation shutdown.
		Ticket read(PublicRead, Callback);
		Ticket send(PrivateCall, Callback);
		Ticket connect(std::string const& url, std::string const& protocol, Receive);
		bool transmit(Ticket, std::string text, bool ping = false);
		struct Load
		{
			unsigned queued, active;
		};
		Load load() const;
		std::uint64_t delay(Provider) const;
		void cancel(Ticket);
		void stop();
	};
} // namespace retinue::service
