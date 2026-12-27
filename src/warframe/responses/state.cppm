module;

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

export module retinue.warframe.responses;
export import retinue.observation;
export import retinue.inbox;
export import retinue.warframe.layout;

export namespace retinue::warframe::responses
{
	using Clock = session::Poll::Clock;
	using session::Address;
	inline constexpr auto cadence = std::chrono::milliseconds(7);
	inline constexpr std::size_t max_body = 0x9e2000 - 1;

	struct Payload
	{
		std::shared_ptr<std::string const> bytes;
		bool indirect;
		bool inventory;
	};

	class Reader
	{
		Address base_;
		layout::Http layout_;
		Address previous_{};
		std::optional<Payload> retained_;
		std::array<char, 65536> block_;

	public:
		Reader(Address base, layout::Http layout) : base_(base), layout_(layout) {}
		// A successful empty result means idle or unchanged, never an unreadable field.
		Result<std::optional<Payload>> poll(session::Observation& memory);
	};

	struct Sample
	{
		session::ProcessId process;
		Payload payload;
		Clock::time_point captured;
		std::chrono::system_clock::time_point timestamp;
		std::uint64_t sequence;
	};

	struct Timing
	{
		std::uint64_t count{}, total_us{}, max_us{};
		void add(Clock::duration elapsed);
	};

	struct Statistics
	{
		Timing work, interval;
		std::uint64_t candidates{}, candidate_bytes{}, read_errors{};
		session::Backlog queue;
		std::optional<Error> last_error;
	};

	class Feed
	{
	public:
		enum class Mode
		{
			changes,
			inventory
		};
		static Result<std::unique_ptr<Feed>> start(session::Loaded const& game, layout::Http layout, Mode mode);
		~Feed();
		Feed(Feed const&) = delete;
		int fd() const;
		Result<std::optional<Clock::time_point>> started() const;
		Result<std::optional<Sample>> next();
		Statistics statistics() const;
		void stop();

	private:
		struct State;
		explicit Feed(std::unique_ptr<State> state);
		std::unique_ptr<State> state_;
	};
} // namespace retinue::warframe::responses
