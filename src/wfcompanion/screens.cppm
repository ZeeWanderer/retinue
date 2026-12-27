module;

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

export module retinue.wf.screens;
export import retinue.wf.health;
export import retinue.warframe.ui;

export namespace retinue::wf
{
	using Opening = Signals::Trigger;
	inline constexpr auto reward_lifetime = std::chrono::seconds{15};

	struct RelicLabels
	{
		Opening opening;
		std::string era;
		std::vector<std::string> names;
		std::optional<Error> error;
		bool from_ocr{};
	};

	Result<RelicLabels> recognize(Opening, char const* image, std::stop_token stop = {});

	// Recognition and reward identification share one recapture per opening.
	struct RelicRecovery
	{
		std::optional<RelicLabels> result;
		std::optional<Time> due;
		bool retried{};

		bool retry(Opening const&, Time);
		bool complete(Signals const&, Result<RelicLabels>, PanelChecks&, Time);
	};

	struct ScreenSample
	{
		ScreenChecks checks;
		std::optional<RelicLabels> relic;
		warframe::ui::KioskState kiosk;
		Time valid_until{};
		std::optional<Opening> pending_reward{};
		void reconcile(std::optional<Opening> const& requested);
		void accept(warframe::ui::KioskState state, Time now);
		bool expire(Time now);
	};

	// Game reads have one owner. The socket and presentation owner can retire
	// an opening immediately, even while a slow movie walk is still running.
	class Screens
	{
		struct Reader;
		std::shared_ptr<Reader> reader_;
		session::Operation<ScreenSample> scan_;
		Time due_{};
		bool refresh_{};
		ScreenSample latest_;
		std::optional<Opening> requested_, console_;
		session::Operation<RelicLabels> recognition_;
		RelicRecovery recovery_;
		bool unavailable_{};
		Time retry_{};
		bool sample(compute::Executor&, Report const&, Time);
		bool recover(compute::Executor&, Signals const&, PanelChecks&, Time);

	public:
		Screens() = default;
		Screens(Screens const&) = delete;
		void reset();
		void watch(session::Poll&, std::optional<Time>&) const;
		bool advance(compute::Executor&, Report const&, Signals const&, PanelChecks&, Time now);
		RelicRecovery& recovery()
		{
			return recovery_;
		}
		ScreenSample const& current() const
		{
			return latest_;
		}
	};
} // namespace retinue::wf
