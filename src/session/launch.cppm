module;

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

export module retinue.launch;
export import retinue.process;

export namespace retinue::session
{

	[[nodiscard]] Result<std::optional<std::string>> installation(unsigned steam_app);
	[[nodiscard]] Result<std::vector<std::string>> installations(unsigned steam_app);
	struct LaunchField
	{
		std::size_t key, value, end;
		std::optional<std::string> command;
	};
	[[nodiscard]] Result<std::optional<LaunchField>> launch_field(std::string_view document, unsigned steam_app);

	struct SteamSetup
	{
		unsigned app;
		std::string companion, receipt, account;
		bool restore, preview;
	};
	struct SetupReport
	{
		std::string config;
		bool changed;
	};
	[[nodiscard]] bool steam_running();
	[[nodiscard]] Result<SetupReport> configure_steam(SteamSetup const& setup, bool (*busy)() = steam_running);
	// Capture on entry, before the installation directory can be exchanged.
	[[nodiscard]] Result<std::string> const& installed_executable();

	struct Resume
	{
		std::string installed;
		std::optional<ProcessId> child;
		std::string state;
	};

	struct Replacement
	{
		char const* application;
		char const* enable_env;
		char const* handoff_env;
		unsigned schema;
		bool (*validate)(std::string_view json);

		[[nodiscard]] Result<bool> enabled() const;
		[[nodiscard]] bool check() const;
		[[nodiscard]] Result<std::optional<Resume>> resume() const;
	};

	// Start on the event owner before creating threads. The game is observed,
	// never owned: ending this lifetime must not terminate the game.
	class Lifetime
	{
	public:
		[[nodiscard]] static Result<std::unique_ptr<Lifetime>> start(
			Replacement config, char** argv, char** command, std::optional<Resume> const& prior);
		~Lifetime();
		Lifetime(Lifetime const&) = delete;

		[[nodiscard]] std::optional<ProcessId> child() const;
		[[nodiscard]] bool pending() const;
		[[nodiscard]] bool admitting() const;
		// Release owned child processes after validation. If exec fails the
		// event loop continues, so the resources must be restartable.
		void before_exec(std::move_only_function<void() noexcept> release);
		void watch(Poll& poll, std::optional<Poll::Clock::time_point>& until) const;
		// No checkpoint until the application has drained interactive work.
		// A completed game or stop request takes priority over replacement.
		[[nodiscard]] Result<std::optional<int>> advance(std::optional<std::string_view> checkpoint);

	private:
		struct State;
		explicit Lifetime(std::unique_ptr<State>);
		std::unique_ptr<State> state_;
	};

} // namespace retinue::session

namespace retinue::session::detail
{
	Result<Fd> seal(
		Replacement config, std::string const& installed, std::optional<ProcessId> child, std::string_view state);
	std::string ready(Replacement config);
} // namespace retinue::session::detail
