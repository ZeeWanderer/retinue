module;
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.poe2.session;
export import retinue.poe2.model;
import retinue.protocol.common;

export namespace retinue::service
{
	struct ObserveExile
	{
		struct Origin
		{
			unsigned pid;
			std::uint64_t started;
			std::string executable;
			std::uint64_t image_base;
			bool operator==(Origin const&) const = default;
		};
		std::uint64_t sequence{}, observed_ms{};
		std::variant<poe2::state::Snapshot, std::string> reading;
		std::optional<Origin> process{};
		bool operator==(ObserveExile const&) const = default;
	};
	struct WatchExile
	{
		Cursor applied;
		bool events{};
		bool include_history{};
	};
	struct RestartExile
	{
		Cursor observed;
	};
	struct SetLiveSearches
	{
		std::vector<std::string> keys;
	};
	struct WatchLiveSearches
	{
		Cursor applied;
	};
	struct LiveSearches
	{
		struct Batch
		{
			std::string key;
			unsigned count;
		};
		Cursor cursor;
		bool active{};
		bool gap{};
		std::vector<Batch> batches;
	};
	struct ExileProgress
	{
		struct Totals
		{
			std::uint64_t elapsed_ms{};
			std::optional<std::int64_t> net_xp, net_gold;
			std::uint64_t deaths{};
		};
		struct Visit
		{
			poe2::state::Zone area;
			Totals totals;
		};
		Totals session;
		std::optional<Visit> current;
		std::vector<Visit> recent;
		std::uint64_t completed{}, town_ms{}, field_ms{};
		std::optional<std::uint64_t> xp_per_hour, eta_seconds;
	};
	struct ExileEvent
	{
		enum class Kind
		{
			scene = 1,
			character,
			area,
			panel,
			level,
			xp,
			gold,
			death,
			unique_death
		};
		using Value = std::variant<std::monostate, std::int64_t, bool, std::string, poe2::state::Zone>;
		std::uint64_t sequence{}, observed_ms{};
		Kind kind{};
		std::string subject;
		Value before, after;
		unsigned entity{};
		std::uint64_t address{}, tree{};
		unsigned area{};
	};
	struct ExileSession
	{
		Cursor cursor;
		std::optional<GameLease> lease;
		std::optional<ObserveExile> latest;
		std::optional<poe2::state::Identity> identity;
		std::optional<ExileProgress> progress;
		std::vector<ExileEvent> events;
		bool gap{};
		bool historical{};
	};
} // namespace retinue::service
