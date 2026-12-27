module;

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

export module retinue.desktop;
export import retinue.loop;

export namespace retinue::session
{
	class GameFocus
	{
		struct State;
		std::unique_ptr<State> state_;
		explicit GameFocus(std::unique_ptr<State>);

	public:
		static Result<std::unique_ptr<GameFocus>> connect(std::string window_class);
		~GameFocus();
		std::uint32_t window() const;
		Result<bool> sample(std::uint32_t pid, Poll::Clock::time_point now);
		void watch(Poll&, std::optional<Poll::Clock::time_point>&) const;
	};

	Status desktop_entry(std::string const& id, bool screenshot);

	struct Binding
	{
		std::string app_id, id, description, trigger;
		bool release{};
		bool screenshot{};
	};

	class GlobalShortcut
	{
		struct State;
		std::unique_ptr<State> state_;
		explicit GlobalShortcut(std::unique_ptr<State>);

	public:
		static Result<std::unique_ptr<GlobalShortcut>> bind(Binding);
		~GlobalShortcut();
		Result<unsigned> drain(Poll::Clock::time_point now);
		void watch(Poll&, std::optional<Poll::Clock::time_point>&) const;
		[[nodiscard]] bool granted() const;
	};
} // namespace retinue::session
