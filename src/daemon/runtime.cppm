module;
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <uv.h>

export module retinue.daemon.runtime;
export import retinue.operations;
import retinue.daemon.storage.store;
export import retinue.daemon.reads;

export namespace retinue::service
{
	class Runtime
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Send = Publish;
		using PageSend = PublishPage;
		Runtime(Store&, Notifications);
		~Runtime();
		bool start(uv_loop_t&, std::string const& directory, bool managed, Send, PageSend);
		void serve();
		Cursor cursor() const;
		ServiceStatus status() const;
		bool idle() const;
		void tick();
		void stop();

		void desktop(bool connected);
		void attach(GameLease, int companion, session::ProcessId process);
		void submit(std::uint64_t peer, int caller, Operation, std::optional<Game> producer);
		void disconnect(std::uint64_t peer, std::optional<Game> producer, bool desktop);
	};
} // namespace retinue::service
