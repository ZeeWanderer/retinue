module;

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

export module retinue.wf.commands;
export import retinue.wf.health;

export namespace retinue::wf
{
	inline constexpr char application[] = "io.github.zeewanderer.wfcompanion";
	inline constexpr char game_class[] = "steam_app_230410";

	struct Presence
	{
		std::optional<session::ProcessId> process;
		bool overlay{true}, hud{}, launcher{}, connected{}, bridge{}, inventory{};
		std::string_view version;
		std::uint64_t debug_lines{};
	};

	struct CaptureRequest
	{
		std::string job, directory;
		Time start, end;
		std::uint64_t timestamp;
	};

	struct CaptureResult
	{
		std::string_view state;
		std::optional<Error> error;
		std::uint64_t elapsed{}, read{}, written{};
	};

	struct Visibility
	{
		bool overlay{true};
		std::optional<bool> hud;
	};

	class Commands
	{
		session::Operation<CaptureResult> capture_;
		std::optional<CaptureRequest> active_;
		std::stop_source stop_;
		struct Job
		{
			CaptureRequest request;
			Signals::Trigger opening;
		};
		std::optional<Job> pending_;
		std::optional<CaptureRequest> armed_;
		Visibility visibility_;
		bool started_{};
		std::uint64_t sequence_{};
		std::optional<service::CaptureStatus> status_;
		std::uint64_t revision_{};

		void outcome(CaptureRequest const&, CaptureResult const&);
		void cancel();
		void start(compute::Executor&, Report const&);
		void collect();

	public:
		explicit Commands(Visibility visibility = {}) : visibility_(visibility) {}
		Visibility visibility() const
		{
			return visibility_;
		}
		~Commands();
		service::CommandResult apply(service::Dispatch const&, Time);
		void advance(compute::Executor&, Report const&, Signals const&, Time);
		void interrupt();
		auto const& status() const
		{
			return status_;
		}
		auto revision() const
		{
			return revision_;
		}
		void watch(session::Poll&, std::optional<Time>&) const;
		bool holding() const;
		Presence presence(Report const&, EventStatus const&, bool connected, std::string_view version) const;
	};

	Result<std::string> screenshot(char const* path);
} // namespace retinue::wf

namespace retinue::wf
{
	inline constexpr auto capture_timeout = std::chrono::milliseconds(30000);
	CaptureResult record(CaptureRequest const&, Signals::Trigger const&, session::Loaded const&,
		std::uint64_t generation, Profile const*, std::stop_token);
} // namespace retinue::wf
