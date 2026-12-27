module;

#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wf.health;
export import retinue.wf.collector;
export import retinue.warframe.events;
export import retinue.operation;
export import retinue.session.service;

export namespace retinue::wf
{
	using Time = Clock::time_point;
	inline void wake_at(std::optional<Time>& until, Time when)
	{
		if (!until || when < *until) until = when;
	}

	struct EventStatus
	{
		bool active{}, received{};
		std::uint64_t lines{}, interruptions{};
		std::optional<Error> error;
		session::Backlog queue;
	};

	struct Signals
	{
		struct Trigger
		{
			warframe::Signal type;
			Time observed;
			std::chrono::system_clock::time_point timestamp;
			bool operator==(Trigger const&) const = default;
		};
		std::optional<Trigger> relic, console;
		std::optional<Trigger> last_reward;
		std::string last_era;
		bool dismissed{};
		bool after_reward() const;
		void dismiss(Trigger const&);
		void apply(warframe::DebugLine const& line);
	};

	class GameEvents
	{
		std::unique_ptr<warframe::Events> stream_;
		Time retry_{};
		std::uint64_t dropped_{};
		EventStatus status_;
		Signals signals_;

	public:
		bool advance(session::Running const&, Time);
		void watch(session::Poll&, std::optional<Time>&) const;
		EventStatus const& status() const
		{
			return status_;
		}
		Signals& signals()
		{
			return signals_;
		}
		Signals const& signals() const
		{
			return signals_;
		}
	};

	struct MetadataStatus
	{
		bool active{};
		std::optional<Error> error;
		std::optional<std::uint64_t> received;
		bool cached{};
	};

	class Metadata
	{
		session::Operation<service::EquipmentPools> scan_;
		MetadataStatus status_;
		std::optional<service::EquipmentPools> captured_;
		session::Read lookup_;
		bool sent_{};
		std::optional<std::uint32_t> seed_;
		Time deadline_{}, publish_after_{};

	public:
		void reset();
		void connected()
		{
			sent_ = false;
			publish_after_ = {};
		}
		bool advance(compute::Executor&, Report const&, Time);
		void watch(session::Poll&, std::optional<Time>&) const;
		std::optional<service::Rotation> next(Report const&);
		void failed(Time);
		MetadataStatus const& status() const
		{
			return status_;
		}
	};

	struct ScreenChecks
	{
		std::uint64_t revision{};
		Evidence selection, rewards, bindings, registry, kiosk, tooltip;

		void scan_stopped(Error error);
	};
	struct PanelChecks
	{
		std::uint64_t revision{};
		Evidence recommendations, reward_data, inventory, match, market, reward_art;
		Evidence selection_ocr, rewards_ocr;
	};

	struct Snapshot
	{
		Report const& report;
		EventStatus const& events;
		MetadataStatus const& metadata;
		ScreenChecks const& screen;
		PanelChecks const& panel;
		service::CollectorSample collectors() const;
		service::ReportHealth health(bool overlay, bool hud) const;
		std::string sources(std::optional<service::CaptureStatus> const&) const;
	};
} // namespace retinue::wf
