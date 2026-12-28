module;

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <sys/types.h>

export module retinue.wf.collector;
export import retinue.wf.inventory;

export namespace retinue::wf
{
	Result<std::string> describe(session::Running const& state);

	struct Profile
	{
		session::FileIdentity file;
		warframe::layout::Bindings fields;
	};

	std::uint64_t now_ms();

	// Snapshots coalesce. Carry a failure across a recovery so even a brief
	// outage is represented when the socket catches up.
	struct Evidence
	{
		std::uint64_t checked{}, failed{};
		std::optional<Error> error;
		std::optional<Clock::time_point> absent_since;
		void observe(std::optional<Error> issue, std::uint64_t& revision);
		void absent(Clock::time_point, bool required, Error, std::uint64_t& revision);
		bool failing{};
	};

	struct Checks
	{
		std::uint64_t revision{};
		Evidence bindings, account, http, native, gear;

		void profile_absent(Clock::time_point now);
		void inventory_result(Result<Change> const& result);
		void gear_result(GearStatus status);
	};

	struct Report
	{
		std::optional<session::ProcessId> process, launcher;
		std::shared_ptr<session::Running const> session;
		std::shared_ptr<Profile const> profile;
		Checks checks;
		std::uint64_t generation{};
		InventoryPair inventory;
		std::optional<std::uint32_t> seed;
		std::optional<Error> discovery, response;
		std::uint64_t updates{};
		std::optional<std::uint64_t> received;
		bool sampling{};
		warframe::responses::Statistics stats;
		warframe::responses::Timing decode, delay;
	};

	class Collector
	{
	public:
		static Result<std::unique_ptr<Collector>> start(std::optional<pid_t> selected, std::string checkpoint);
		~Collector();
		Collector(Collector const&) = delete;
		[[nodiscard]] int fd() const;
		Result<std::optional<Report>> next();
		void pause(bool desired);
		bool paused() const;

	private:
		struct State;
		explicit Collector(std::unique_ptr<State>);
		std::unique_ptr<State> state_;
	};
} // namespace retinue::wf
