module;

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

export module retinue.wayland;
export import retinue.pump;
export import retinue.controls;
import retinue.compute;

export namespace retinue::wayland
{

	enum class Edge
	{
		top,
		bottom,
		left,
		right,
		top_left,
		top_right,
		bottom_left,
		bottom_right
	};

	struct ResizeBorder
	{
		double thickness{}, corner{};
		[[nodiscard]] std::optional<Edge> hit(paint::Extent size, ui::Point position) const;
	};

	struct WindowOptions
	{
		enum class Role
		{
			desktop,
			overlay
		};
		Role role = Role::desktop;
		std::string application;
		std::string title;
		paint::Extent initial{960, 640};
		// Lives on the event owner and outlives the window.
		session::Controller* controller{};
		bool reduced_motion{};
		// Client decorations use surface coordinates, independent of buffer density.
		std::function<ResizeBorder()> resize_border{};
	};

	class Display
	{
	public:
		[[nodiscard]] static Result<Display> connect();
		[[nodiscard]] Status dispatch(session::Poll& poll, std::optional<ui::Time> deadline = {});
		[[nodiscard]] bool overlays() const;

	private:
		friend class Window;
		struct Connection;
		explicit Display(std::shared_ptr<Connection> link) : link_(std::move(link)) {}
		std::shared_ptr<Connection> link_;
	};

	class Window
	{
	public:
		[[nodiscard]] static Result<std::unique_ptr<Window>> open(
			Display const& display, compute::Executor& executor, WindowOptions options);
		~Window();
		Window(Window const&) = delete;

		[[nodiscard]] bool closed() const;
		[[nodiscard]] bool configured() const;
		[[nodiscard]] bool drawing() const;
		[[nodiscard]] bool pendingPresentation() const;
		[[nodiscard]] std::size_t layer_bytes() const;
		void clear_layers();
		// An editor transfers activation from the game to a native surface.
		// This authorizes presentation, never game-specific key grabs.
		[[nodiscard]] bool overlayActive(bool gameActive, ui::Time now);
		[[nodiscard]] paint::Extent extent() const;
		[[nodiscard]] paint::Extent configured_extent() const;
		void minimum_size(paint::Extent size);
		[[nodiscard]] double scale() const;
		[[nodiscard]] bool maximized() const;
		void maximize(bool on);
		void minimize();
		void begin_move(session::Pointer const& press);
		[[nodiscard]] ui::Interaction* input();
		[[nodiscard]] Status mount(ui::ViewTree root, ui::Fonts fonts = {});
		// Drain accepted input before dispatching application work. advance()
		// also drains the queue for hosts with no separate effects phase.
		[[nodiscard]] Status deliverInput(ui::Time now);
		void watch(session::Poll& poll) const;
		[[nodiscard]] Status advance(ui::Time now);
		void hide();

	private:
		struct State;
		explicit Window(std::unique_ptr<State>);
		std::unique_ptr<State> state_;
	};

} // namespace retinue::wayland
