module;
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module retinue.protocol.common;
export import retinue.result;
export import retinue.process;

export namespace retinue::service
{
	struct Cursor
	{
		std::uint64_t epoch{}, revision{};
		bool operator==(Cursor const&) const = default;
	};

	enum class Game
	{
		warframe = 1,
		poe2,
		arc
	};
	struct AttachGame
	{
		Game game;
		session::ProcessId process;
	};
	struct GameLease
	{
		Game game;
		std::uint64_t epoch, lease{};
	};
	struct Check
	{
		std::string name;
		std::optional<bool> passed;
		std::string detail;
		bool operator==(Check const&) const = default;
	};
	struct CaptureStatus
	{
		std::string job, state, directory, error;
		std::uint64_t elapsed_ms{}, read_bytes{}, written_bytes{}, expires_ms{};
		bool operator==(CaptureStatus const&) const = default;
		bool finished() const
		{
			return state == "saved" || state == "partial" || state == "failed" || state == "cancelled" ||
			       state == "expired";
		}
	};
	struct ReportHealth
	{
		std::string build;
		bool overlay{}, hud{};
		std::vector<Check> checks;
		std::optional<CaptureStatus> capture{};
		std::string player_sources{};
	};
	struct CollectorSample
	{
		struct Timing
		{
			std::uint64_t count, total_us, max_us;
		};
		struct Queue
		{
			std::uint64_t items, bytes, peak_items, peak_bytes, dropped_items;
		};
		std::uint64_t observed_ms;
		bool active;
		std::uint64_t updates, read_errors, candidates, candidate_bytes;
		Queue queue;
		Timing interval, work, delay, decode;
		bool debug_active;
		std::uint64_t debug_lines;
		Queue debug_queue;
	};
	struct ReadCollectors
	{
		enum class Action
		{
			snapshot = 1,
			start,
			next,
			stop
		};
		Action action;
		unsigned seconds{};
		std::string job{};
	};
	struct CollectorReport
	{
		struct Job
		{
			enum class State
			{
				running = 1,
				completed,
				cancelled,
				interrupted
			};
			std::string id;
			State state;
			std::uint64_t started_ms, expires_ms;
			unsigned samples{}, skipped{};
		};
		std::optional<CollectorSample> sample{};
		std::optional<Job> watch{};
		std::vector<Job> jobs{};
	};
	struct ReadService
	{
	};
	struct SetLifetime
	{
		std::optional<unsigned> idle_seconds;
	};
	struct WorkerLifetime
	{
		unsigned unit_seconds;
		std::optional<unsigned> override_seconds;

		unsigned seconds() const
		{
			return override_seconds.value_or(unit_seconds);
		}
	};
	struct ServiceStatus
	{
		std::uint64_t epoch;
		std::string build;
		unsigned pending_requests, active_graphs, desktops;
		std::vector<Game> games;
		std::uint64_t uptime_ms{};
		unsigned http_queued{}, http_active{};
		struct Market
		{
			unsigned waiting{}, items{}, prices{}, books{}, failed_books{};
			std::uint64_t observed_ms{}, age_ms{};
			bool stale{}, catalog_failed{}, cache_write_failed{}, loading{}, pricing{};
		} market{};
		std::optional<WorkerLifetime> lifetime{};
	};
	struct ReadSession
	{
		Game game;
	};
	struct Session
	{
		Game game;
		session::ProcessId process;
		std::optional<ReportHealth> health;
	};
	struct ReadIncidents
	{
		Game game;
		bool history{};
	};
	struct Incidents
	{
		struct Evidence
		{
			std::string build, detail;
			std::uint64_t last, report;
		};
		struct Issue
		{
			std::string name, build, detail;
			std::uint64_t first, last, count;
			std::optional<std::uint64_t> resolved{};
			std::vector<Evidence> previous{};
		};
		std::vector<Issue> issues;
		bool history{};
	};
	enum class Action
	{
		hud_show = 1,
		hud_hide,
		overlay_show,
		overlay_hide,
		capture_rewards,
		cancel_capture,
		refresh_status,
		sample_collectors
	};
	struct Command
	{
		Game game;
		Action action;
		std::string directory;
		unsigned timeout_ms{};
		bool wait_for_reader{};
	};
	struct WatchCommand
	{
		GameLease owner;
	};
	struct Dispatch
	{
		std::uint64_t ticket;
		Command command;
	};
	struct CommandResult
	{
		std::uint64_t ticket;
		bool applied;
		std::string detail;
		std::optional<CollectorSample> sample{};
	};

	struct Receipt
	{
	};
	enum class EffectState
	{
		unknown,
		confirmed,
		rejected,
		observed,
		reviewed
	};
	struct EffectReceipt
	{
		std::string identity;
		EffectState state;
	};
	enum class ImageSource
	{
		wf_market = 1,
		wf_catalog,
		wf_level,
		poe_cdn
	};
	struct ReadImage
	{
		ImageSource source;
		std::string name;
		bool refresh{};
	};
	struct ReportArtwork
	{
		struct Outcome
		{
			ImageSource source;
			std::string name;
			bool decoded;
		};
		static constexpr unsigned limit = 128;
		std::vector<Outcome> results;
	};
	struct ImageObject
	{
		std::string path, digest;
		std::uint64_t size;
		bool stale{};
	};
	struct ArtworkCache
	{
		enum class Action
		{
			measure = 1,
			clear
		};
		Action action;
		std::uint64_t epoch{};
		std::optional<Game> game{};
	};
	struct ArtworkUsage
	{
		std::uint64_t epoch{}, files{}, bytes{};
		std::optional<std::uint64_t> cleared_bytes;
		std::optional<Game> game{};
		std::string directory{};
		std::uint64_t images{};
	};
	struct AttachDesktop
	{
	};
	struct DesktopLease
	{
		std::uint64_t epoch;
	};

	struct LocalCatalog
	{
		std::string directory;
		std::vector<std::string> files;
		bool include_excluded{};
	};
	struct WorldFile
	{
		std::string path;
		unsigned ttl_seconds{};
	};
	struct ReadDataset
	{
		std::string dataset, filter;
		std::vector<std::string> fields;
		std::string order;
		bool descending{};
		unsigned offset{}, limit{100};
		std::optional<Cursor> expected;
		std::uint64_t as_of_ms{};
		std::string view{};
		std::optional<LocalCatalog> local{};
		std::optional<WorldFile> snapshot{};
		std::string language{};

		bool valid_language() const
		{
			return language.empty() ||
			       (dataset == "announcements" && language.size() <= 32 &&
					   language.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
						   language.npos);
		}
	};
	struct DatasetPage
	{
		struct Json
		{
			std::string bytes;
			bool operator==(Json const&) const = default;
		};
		using Value = std::variant<std::monostate, std::string, std::uint64_t, double, bool, std::int64_t, Json>;
		Cursor cursor;
		std::vector<std::string> fields;
		std::vector<std::vector<Value>> rows;
		unsigned total{};
		std::uint64_t as_of_ms{};
		std::uint64_t stale_observed_ms{};
		std::uint64_t world_revision{};
	};

	enum class Fault
	{
		incompatible = 1,
		invalid,
		busy,
		conflict,
		reused_id,
		expired,
		storage,
		timeout,
		provider
	};
} // namespace retinue::service
