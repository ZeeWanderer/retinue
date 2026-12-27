module;

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

export module retinue.warframe.events;
export import retinue.game;
export import retinue.inbox;

export namespace retinue::warframe
{

	enum class Signal
	{
		rewards,
		selection,
		dismiss_selection,
		console
	};

	struct DebugLine
	{
		session::Poll::Clock::time_point observed;
		std::chrono::system_clock::time_point timestamp;
		std::uint32_t sender;
		std::string message;
		[[nodiscard]] std::optional<Signal> signal() const;
	};

	using session::Backlog;

	// One stream for this game lifetime. Poll fd(), then drain next() until
	// empty before waiting again. Terminal errors follow already accepted data.
	class Events
	{
	public:
		static Result<std::unique_ptr<Events>> start(session::Running const& game);
		~Events();
		Events(Events const&) = delete;

		[[nodiscard]] int fd() const;
		[[nodiscard]] Result<std::optional<session::Poll::Clock::time_point>> started() const;
		[[nodiscard]] Result<std::optional<DebugLine>> next();
		[[nodiscard]] Backlog backlog() const;

	private:
		struct State;
		explicit Events(std::unique_ptr<State> state);
		std::unique_ptr<State> state_;
	};
} // namespace retinue::warframe

namespace retinue::warframe::detail
{
	struct Receiver
	{
		virtual void connected() = 0;
		virtual void push(DebugLine line) = 0;

	protected:
		~Receiver() = default;
	};

	Status stream(session::ProcessId process, session::Proton const& proton, int stop, Receiver& receiver);
} // namespace retinue::warframe::detail
