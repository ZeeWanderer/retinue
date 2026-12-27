module;
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

export module retinue.wfgui.domain.preferences;
import retinue.operation;

export namespace retinue::wfgui
{

	// An absent file path selects a completely isolated preview.
	class Preferences
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		using Time = std::chrono::steady_clock::time_point;
		explicit Preferences(
			std::optional<std::filesystem::path> file = {}, std::optional<unsigned> scale_override = {});
		~Preferences();
		unsigned scale() const;
		bool favorite(std::string_view id) const;
		std::string_view error() const;
		bool dirty() const;

		void scale(unsigned percent, Time now);
		void toggle(std::string id, Time now);
		void watch(session::Poll&) const;
		void advance(compute::Executor&, Time now);
		[[nodiscard]] Status flush(compute::Executor&);
	};

} // namespace retinue::wfgui
