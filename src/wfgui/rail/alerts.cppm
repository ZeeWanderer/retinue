module;
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wfgui.app:alerts;
export import retinue.wfgui.domain.session;
export import retinue.surface;

export namespace retinue::wfgui
{
	enum class AlertField
	{
		lifetime,
		tier,
		mission,
		location,
		path
	};
	using Rules = std::vector<service::FissureFilter>;

	struct ActivityIssue
	{
		std::string_view reason;
		std::string sources;
		unsigned count;
	};
	std::vector<ActivityIssue> activity_issues(
		std::string_view calendar, std::string_view policy, std::string_view fissures);

	struct RuleDraft
	{
		service::Cursor base;
		Rules rows;
		bool operator==(RuleDraft const&) const = default;
	};

	struct AlertInvoker
	{
		AlertField field;
		unsigned row{};
		bool operator==(AlertInvoker const&) const = default;
	};

	struct AlertChoice
	{
		AlertField field;
		service::Cursor base;
		unsigned row, selected;
		ui::Observable<unsigned> highlight;
		std::vector<std::string> options;
		bool operator==(AlertChoice const&) const = default;
		ui::Rect placement(ui::Rect anchor, ui::Size area) const;
		static constexpr double line = 28;
		static constexpr unsigned target(unsigned index)
		{
			return index + 1;
		}
	};

	constexpr std::array alert_modes = {service::Mode::off, service::Mode::session, service::Mode::persistent};
	std::string alert_name(service::Mode);
	std::string alert_label(AlertField, std::string const&);
} // namespace retinue::wfgui
