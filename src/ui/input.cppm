module;

#include <memory>
#include <optional>
#include <utility>

export module retinue.surface:input;
export import retinue.layout;

export namespace retinue::ui
{

	class Surface;

	enum class PointerButton
	{
		primary,
		secondary,
		middle
	};

	// Pointer and keyboard state belong to the event loop. A render submission
	// sees only the values the application has elected to display.
	class Interaction
	{
	public:
		[[nodiscard]] Layout const& accepted() const
		{
			return layout_;
		}
		[[nodiscard]] Pick const& hover() const
		{
			return hover_;
		}
		[[nodiscard]] Pick const& captured() const
		{
			return captured_;
		}
		[[nodiscard]] bool pressed() const
		{
			return !dragged_ && button_ == PointerButton::primary && captured_.control && hover_.control &&
			       captured_.control->target == hover_.control->target;
		}
		[[nodiscard]] std::optional<Control> const& focus() const
		{
			return focus_;
		}
		[[nodiscard]] bool keyboard_focus() const
		{
			return keyboard_ && focus_.has_value();
		}

		Pick const& move(Point point)
		{
			updateHover(point);
			if (!dragged_ && captured_.control && button_ == PointerButton::primary)
			{
				auto& handler = captured_.control->target.handler;
				if (handler.dragDistance >= 0)
				{
					auto s = handler.scale;
					DragValue value{{}, {start_.x / s, start_.y / s}, {point.x / s, point.y / s}};
					dragged_ = value.location != value.startLocation && value.reached(handler.dragDistance);
				}
			}
			return captured_.control ? captured_ : hover_;
		}

		void leave()
		{
			point_.reset();
			hover_ = {};
		}

		Pick const& press(Point point, PointerButton button = PointerButton::primary)
		{
			updateHover(point);
			if (captured_.control) return captured_;
			button_ = button;
			start_ = point;
			dragged_ = false;
			captured_ = button == PointerButton::secondary && layout_ ? layout_->contextAt(point) : hover_;
			if (button == PointerButton::primary)
			{
				keyboard_ = false;
				if (!hover_.control) focus_.reset();
				else if (hover_.control->target.focusable()) focus_ = hover_.control;
				else if (hover_.control->target.handler.role != Role::thumb) focus_.reset();
			}
			return captured_;
		}

		[[nodiscard]] std::optional<Action> release(Point point, PointerButton button = PointerButton::primary)
		{
			if (button != button_ || !captured_.control)
			{
				updateHover(point);
				return {};
			}
			move(point);
			auto target = captured_.control->target;
			cancel();
			if (dragged_ || target.handler.role == Role::thumb) return {};
			if (button == PointerButton::secondary && layout_)
			{
				auto hit = layout_->contextAt(point);
				if (!hit.control || hit.control->target != target) return {};
			}
			else if (!hover_.control || hover_.control->target != target) return {};
			return target.handler.action;
		}

		void cancel()
		{
			captured_ = {};
		}

		void blur()
		{
			cancel();
			leave();
			focus_.reset();
			keyboard_ = false;
		}

		void requestFocus(std::optional<Action> action)
		{
			if (!action)
			{
				focus_.reset();
				keyboard_ = false;
			}
			else if (layout_)
			{
				if (auto control = layout_->focusTarget(*action))
				{
					focus_ = std::move(control);
					keyboard_ = true;
				}
			}
		}

		bool tab(bool reverse = false)
		{
			if (!layout_) return false;
			std::optional<Target> from;
			if (focus_) from = focus_->target;
			focus_ = layout_->tab(from, reverse);
			keyboard_ = true;
			return focus_.has_value();
		}

		[[nodiscard]] KeyboardPath keyboard(bool reverse = false) const
		{
			if (!layout_) return {};
			return layout_->keyboard(focus_ ? std::optional{focus_->target} : std::nullopt, reverse);
		}
		bool nextSection(bool reverse)
		{
			auto next = keyboard(reverse).next;
			if (!next) return false;
			focus_ = std::move(next);
			keyboard_ = true;
			return true;
		}

	private:
		friend class Surface;
		void updateHover(Point point)
		{
			point_ = point;
			hover_ = layout_ ? layout_->pick(point) : Pick{};
		}

		void publish(Layout next)
		{
			if (next == layout_) return;
			layout_ = std::move(next);
			if (!layout_) return blur();
			if (focus_) focus_ = layout_->locate(focus_->target).control;
			if (captured_.control) captured_ = layout_->locate(captured_.control->target);
			if (point_) hover_ = layout_->pick(*point_);
		}

		Layout layout_;
		Pick hover_, captured_;
		std::optional<Point> point_;
		Point start_{};
		bool dragged_{};
		std::optional<Control> focus_;
		PointerButton button_{};
		bool keyboard_{};
	};

} // namespace retinue::ui
