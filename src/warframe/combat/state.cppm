module;

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.warframe.combat;
export import retinue.observation;
export import retinue.warframe.layout;

export namespace retinue::warframe::combat
{
	using session::Address;

	constexpr unsigned slots = 55, modulus = 1000;
	constexpr std::size_t record_size = 0x190;

	struct Value
	{
		Address address{}, anchor{};
		std::uint32_t rgb{};
		std::int32_t tier{};
		std::uint16_t sequence{};
		bool relative{};
		std::array<char, 4> flags{};
		std::string text;
		bool operator==(Value const&) const = default;
	};

	struct Display
	{
		Value value;
		std::array<char, record_size> bytes;
		float remaining{};
		bool retired{};
	};

	struct Snapshot
	{
		Address native{};
		unsigned mode{}, counter{};
		std::array<Display, slots> records;
		bool same_values(Snapshot const& other) const;
	};

	struct Pool
	{
		session::Observation& memory;
		Address base;
		layout::Damage layout;

		// Absence means the owner or counter changed across a read, not an empty HUD.
		Result<std::optional<Snapshot>> sample(Address owner) const;
	};

	struct Pending
	{
		unsigned sequence;
		std::uint64_t ordinal;
		bool changed{};
	};
	struct Event
	{
		enum class Kind
		{
			display,
			revision,
			gap
		};
		Kind kind;
		std::uint64_t ordinal;
		unsigned slot_or_sequence;
		std::string_view reason{};
	};
	struct Counts
	{
		std::uint64_t displays{}, revisions{}, gaps{};
	};

	class Tracker
	{
		struct Published
		{
			std::uint64_t ordinal;
			Value value;
		};
		std::array<std::optional<Published>, slots> published_;
		Snapshot previous_;
		std::vector<Pending> pending_;
		std::uint64_t next_{};
		Counts counts_;

	public:
		explicit Tracker(Snapshot baseline) : previous_(std::move(baseline)) {}
		Snapshot const& previous() const
		{
			return previous_;
		}
		auto const& pending() const
		{
			return pending_;
		}
		Counts counts() const
		{
			return counts_;
		}
		Result<std::vector<Event>> update(Snapshot current);
	};
} // namespace retinue::warframe::combat
