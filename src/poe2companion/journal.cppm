module;
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

export module retinue.poe2.companion.journal;
export import retinue.poe2.companion.observation;

export namespace retinue::poe2::companion
{
	struct Offer
	{
		std::string player, item, price, league, tab, outgoing;
		unsigned column{}, row{};
		bool here{};
		bool operator==(Offer const&) const = default;
	};
	struct Presence
	{
		std::string player;
		bool here;
	};
	struct Tile
	{
		std::string area;
		unsigned level{}, hash{};
	};
	using Entry = std::variant<Offer, Presence, bool, Tile>;
	struct Monitor
	{
		bool trade{}, away{}, area{};
		bool operator==(Monitor const&) const = default;
	};

	class Journal
	{
		struct Generated
		{
			std::uint64_t tick{};
			unsigned client{};
			Tile area;
		};
		std::optional<Generated> pending_;

	public:
		std::optional<Entry> parse(std::string_view, Monitor);
	};

	struct Changes
	{
		bool gap{}, missing{};
		std::vector<Entry> entries;
	};

	struct LogPosition
	{
		std::uint64_t device{}, inode{}, offset{};
		std::optional<std::uint64_t> trade_from, away_from;
		std::uint64_t reread{};
		bool skip{};
	};

	class Log
	{
		struct Cursor : LogPosition
		{
			Journal journal;
			std::string partial;
			bool area{};
		};
		struct Batch
		{
			Cursor cursor;
			Changes changes;
			bool more{};
		};
		std::filesystem::path directory_;
		Cursor cursor_;
		Monitor monitor_;
		Time due_{};
		session::Operation<Batch> work_;
		Status read(compute::Executor&);
		void reset();

	public:
		void bind(std::optional<session::Loaded> const&);
		std::optional<LogPosition> position() const;
		void resume(LogPosition const&);
		Result<std::optional<Changes>> advance(compute::Executor&, Time, Monitor);
		void watch(session::Poll&, std::optional<Time>&) const;
	};
} // namespace retinue::poe2::companion
