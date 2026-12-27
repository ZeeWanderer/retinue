module;
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

export module retinue.protocol.warframe.world;
export import retinue.protocol.common;

export namespace retinue::service
{
	enum class Mode
	{
		off,
		session,
		persistent
	};
	struct ReadNotifications
	{
	};
	struct WatchNotifications
	{
		Cursor applied;
	};
	struct FissureFilter
	{
		std::string location, mode, steel_path, type;
		bool operator==(FissureFilter const&) const = default;
	};
	struct SetNotifications
	{
		std::string identity;
		std::optional<std::uint64_t> expected;
		Mode mode;
		std::vector<FissureFilter> filters{}; // Empty preserves the current ordered filters.
	};

	struct WatchFissures
	{
		Cursor applied;
	};
	struct WatchCalendar
	{
		Cursor applied;
	};
	struct Calendar
	{
		struct Entry
		{
			std::string id, kind, name, phase, node;
			std::uint64_t starts_ms{}, expiry_ms{};
			bool operator==(Entry const&) const = default;
		};
		Cursor cursor;
		std::vector<Entry> items;
	};

	struct Fissure
	{
		std::string id, tier, mission, node, code;
		std::uint64_t expiry_ms;
		bool hard;
		bool operator==(Fissure const&) const = default;
	};
	struct Fissures
	{
		Cursor cursor;
		std::vector<Fissure> items;
	};

	struct Notifications
	{
		Cursor cursor;
		Mode mode{Mode::off};
		std::vector<FissureFilter> filters;
	};

	using Outcome = std::expected<Notifications, Fault>;
} // namespace retinue::service
