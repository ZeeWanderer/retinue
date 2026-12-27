module;
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

export module retinue.game_input;
export import retinue.loop;

export namespace retinue::session
{
	struct Chord
	{
		std::uint32_t symbol{};
		bool control{}, alt{}, shift{};
		bool operator==(Chord const&) const = default;
	};
	struct WindowBinding
	{
		unsigned id{};
		Chord chord;
		bool operator==(WindowBinding const&) const = default;
	};
	struct Trigger
	{
		unsigned id{};
		std::uint32_t window{};
		int x{}, y{};
		std::uint8_t code{};
		Chord chord;
	};
	struct HoldSample
	{
		int width{}, height{}, dx{}, dy{};
		bool down{};
	};
	class WindowKeys
	{
		struct State;
		std::unique_ptr<State> state_;
		explicit WindowKeys(std::unique_ptr<State>);

	public:
		static Result<std::unique_ptr<WindowKeys>> connect();
		~WindowKeys();
		Status bind(std::uint32_t window, std::span<WindowBinding const>);
		// Binding IDs with an unmapped key or a failed grab, once each in binding order.
		std::span<unsigned const> conflicts() const;
		Result<std::vector<Trigger>> drain();
		// Only valid for the original binding and physical key. Release also checks activation.
		std::optional<HoldSample> sample(Trigger const&);
		Status offer(std::string text);
		void watch(Poll&, std::optional<Poll::Clock::time_point>&) const;
	};

	// A finite, cancellable blocking operation, never a clipboard monitor.
	Result<std::optional<std::string>> copy_from_game(std::uint32_t window, std::stop_token);
} // namespace retinue::session
