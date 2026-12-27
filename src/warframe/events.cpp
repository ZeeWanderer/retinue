module;

#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <pthread.h>
#include <string>
#include <string_view>
#include <utility>

module retinue.warframe.events;

namespace retinue::warframe
{
	std::optional<Signal> DebugLine::signal() const
	{
		if (message.contains("Got rewards")) return Signal::rewards;
		if (message.contains("ThemedProjectionManager.lua: LoadingCompleteEnd")) return Signal::selection;
		if (message.contains("InitMapping for all devices with bindings")) return Signal::dismiss_selection;
		if (message.contains("UIConsoleTrigger::Open()")) return Signal::console;
		return {};
	}

	struct Events::State final : detail::Receiver
	{
		session::ProcessId game;
		session::Proton proton;
		session::Wake stop;
		session::Inbox<DebugLine> inbox;
		pthread_t thread{};

		State(session::Running const& source, session::Wake stop, session::Wake ready)
			: game(source.game->process), proton(source.proton), stop(std::move(stop)),
			  inbox(std::move(ready), 256, 1u << 20)
		{
		}

		void connected() override
		{
			inbox.connected();
		}

		void push(DebugLine line) override
		{
			auto bytes = sizeof(line) + line.message.capacity();
			inbox.push(std::move(line), bytes);
		}

		static void* run(void* data)
		{
			auto& self = *static_cast<State*>(data);
			auto status = detail::stream(self.game, self.proton, self.stop.fd(), self);
			if (!status) self.inbox.fail(status.error());
			return nullptr;
		}
	};

	Result<std::unique_ptr<Events>> Events::start(session::Running const& game)
	{
		if (!game.game || !game.proton.wine_prefix) return fail(Errc::invalid, "Warframe needs a Proton prefix");
		auto stop = session::Wake::open(), ready = session::Wake::open();
		if (!stop) return std::unexpected(stop.error());
		if (!ready) return std::unexpected(ready.error());
		auto state = std::make_unique<State>(game, std::move(*stop), std::move(*ready));
		if (int rc = ::pthread_create(&state->thread, nullptr, State::run, state.get()))
			return fail(Errc::io, "start game events", rc);
		return std::unique_ptr<Events>(new Events(std::move(state)));
	}

	Events::Events(std::unique_ptr<State> state) : state_(std::move(state)) {}

	Events::~Events()
	{
		(void)state_->stop.notify();
		::pthread_join(state_->thread, nullptr);
	}

	int Events::fd() const
	{
		return state_->inbox.fd();
	}
	Result<std::optional<session::Poll::Clock::time_point>> Events::started() const
	{
		return state_->inbox.started();
	}
	Backlog Events::backlog() const
	{
		return state_->inbox.stats();
	}
	Result<std::optional<DebugLine>> Events::next()
	{
		return state_->inbox.next();
	}
} // namespace retinue::warframe
