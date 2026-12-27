module;

#include <cstdint>
#include <memory>
#include <optional>

export module retinue.wf.host;
export import retinue.wf.overlay;
export import retinue.wf.commands;
export import retinue.wayland;
export import retinue.protocol.common;
import retinue.launch;

export namespace retinue::wf
{

	// An opening outlives focus, surface configuration, or a refresh of the prices.
	class Interaction final : public session::Controller
	{
		std::optional<Opening> opening_;
		std::uint64_t relic_revision_{}, tooltip_revision_{};

	public:
		Overlay model;
		void update(Relics const&, Ducats const&);
		void toggle();
		void deactivate();
		std::optional<Opening> dismissed() const
		{
			return model.dismissed() ? opening_ : std::nullopt;
		}
		[[nodiscard]] bool available() const;
	};

	class Host
	{
		compute::Executor& executor_;
		struct State;
		std::unique_ptr<State> state_;

	public:
		enum class Mode
		{
			hidden,
			passive,
			interactive
		};
		explicit Host(compute::Executor&);
		~Host();
		void release() noexcept;
		void advance(Presence presence, Relics const&, Ducats const&, Time now);
		std::optional<Opening> dismissed() const;
		[[nodiscard]] bool holding() const;
		[[nodiscard]] Mode presented() const;
		service::ReportArtwork take_outcomes();
		Status wait(session::Poll&, std::optional<Time> until);
	};
} // namespace retinue::wf
