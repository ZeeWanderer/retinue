module;

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

export module retinue.ui:scroll;
import :program;
import :observation;
import retinue.ui.dialect;

export namespace retinue::ui
{

	struct ScrollGeometry
	{
		double offset, viewport, content;
		double visibleStart, visibleEnd;
		std::optional<GridRange> visibleItems{};
		std::optional<detail::GridRows> grid{};
		bool operator==(ScrollGeometry const&) const = default;
	};

	// Positions and pixel deltas are in surface units. Wheel input is in fractional
	// detents, including Wayland axis_value120 divided by 120.
	class Scroll
	{
	public:
		using Time = std::chrono::steady_clock::time_point;
		Scroll(Observable<double> offset = Observable(0.))
			: offset_(std::move(offset)), motion_(std::make_shared<Motion>())
		{
		}

		bool operator==(Scroll const&) const = default;
		using Changed = std::function<void(ScrollGeometry const&)>;
		[[nodiscard]] Scroll onScrollGeometryChange(
			[[clang::annotate("retinue", dialect::Role::retained)]] Changed changed) const
		{
			auto copy = *this;
			copy.observer_ = std::make_shared<Observer>(std::move(changed), observer_);
			return copy;
		}
		// Publish the initial accepted value, then only changes to the projection.
		// State belongs to this subscription, not to speculative layout attempts.
		template <class Project, class Change>
		[[nodiscard]] Scroll onScrollGeometryChange(
			[[clang::annotate("retinue", dialect::Role::retained)]] Project project,
			[[clang::annotate("retinue", dialect::Role::retained)]] Change change) const
		{
			using Value = std::remove_cvref_t<std::invoke_result_t<Project&, ScrollGeometry const&>>;
			static_assert(std::equality_comparable<Value> && std::copy_constructible<Value>);
			return onScrollGeometryChange(
				[select = std::move(project), notify = std::move(change), last = std::optional<Value>{}](
					ScrollGeometry const& geometry) mutable
				{
					Value value = std::invoke(select, geometry);
					if (last && *last == value) return;
					if constexpr (std::invocable<Change&, std::optional<Value>, Value>)
					{
						auto old = std::move(last);
						last.emplace(value);
						std::invoke(notify, std::move(old), std::move(value));
					}
					else
					{
						last.emplace(value);
						std::invoke(notify, std::move(value));
					}
				});
		}
		void presented(ScrollGeometry const& geometry) const
		{
			if (observer_) observer_->publish(geometry);
		}
		double operator()() const
		{
			return offset_();
		}
		void set(double value) const
		{
			motion_->destination.reset();
			motion_->curve.reset();
			offset_.set(value);
		}
		// A request belongs to one accepted placement, not to every later
		// layout that happens to contain the same row.
		void scrollTo(std::uint64_t id) const
		{
			if (motion_->drag) return;
			motion_->curve.reset();
			motion_->destination = id;
			++motion_->ticket;
			motion_->requests.publish();
		}
		[[nodiscard]] std::uint64_t revealTicket() const
		{
			detail::Observer::access({motion_, &motion_->requests});
			return motion_->destination ? motion_->ticket : 0;
		}
		[[nodiscard]] std::optional<std::uint64_t> takeDestination(std::uint64_t ticket) const
		{
			if (!ticket || ticket != motion_->ticket) return {};
			return std::exchange(motion_->destination, {});
		}

		[[nodiscard]] bool moving() const
		{
			return motion_->curve.has_value();
		}
		[[nodiscard]] bool dragging() const
		{
			return motion_->drag.has_value();
		}

		// A data replacement within the same grid may move its first visible
		// key. Preserve the partial row, but never retarget newer user input.
		void preservePosition(ScrollGeometry const& frame, auto const& before, auto const& after, auto key) const
		{
			if (!frame.grid || !frame.visibleItems || frame.offset <= 0 || frame.offset != offset_() || moving() ||
				dragging() || frame.grid->count != before.size())
				return;
			auto [first, end] = *frame.visibleItems;
			auto columns = frame.grid->columns;
			if (!columns || first >= end || end > before.size() || after.empty()) return;
			auto id = std::invoke(key, before[first]);
			auto found = std::ranges::find(after, id, key);
			if (found == after.end()) return;
			// Inset and gap terms cancel. The nonzero accepted offset implies
			// the old content was taller than the viewport.
			auto delta = [&](std::size_t to, std::size_t from)
			{
				return (double(to / columns) - double(from / columns)) * frame.grid->pitch;
			};
			auto maximum = frame.content - frame.viewport + delta(after.size() - 1, before.size() - 1);
			auto next = frame.offset + delta(std::size_t(found - after.begin()), first);
			jump(next, std::max(0., maximum));
		}

		void wheel(double detents, double maximum, Time now)
		{
			step(60. * detents, maximum, now);
		}
		void step(double distance, double maximum, Time now)
		{
			if (motion_->drag || !std::isfinite(distance) || !distance) return;
			motion_->destination.reset();
			auto start = sample(now);
			auto goal = std::clamp(motion_->curve ? motion_->curve->to : start.y, 0., maximum);
			auto to = std::clamp(goal + distance, 0., maximum);
			if (goal == to && motion_->curve && motion_->curve->to == goal) return;
			auto delta = to - start.y;
			if (!delta)
			{
				jump(to, maximum);
				return;
			}
			auto duration = std::lerp(.2, .1, std::clamp((std::abs(delta) - 120.) / 360., 0., 1.));
			auto slope = std::max(0., start.speed / delta);
			// A steep incoming slope shortens the tail rather than overshooting.
			if (slope) duration = std::min(duration, 1. / (.42 * slope));
			motion_->curve = Curve{now, duration, start.y, to, .42 * slope * duration};
			offset_.set(start.y);
		}

		void jump(double value, double maximum) const
		{
			set(std::clamp(value, 0., maximum));
		}
		void pixels(double delta, double maximum)
		{
			if (!motion_->drag) jump(offset_() + delta, maximum);
		}
		bool tick(Time now)
		{
			if (!motion_->curve) return false;
			return offset_.set(sample(now).y);
		}
		bool grab(ScrollArea const& area, Point point)
		{
			if (!area.grab_bounds().contains(point) || area.track.height <= area.thumb.height) return false;
			bool onThumb = area.thumb.contains(point);
			motion_->drag = Drag{onThumb ? point.y - area.thumb.y : area.thumb.height / 2};
			if (onThumb) jump(area.offset, area.maximum);
			else move(area, point);
			return true;
		}
		void move(ScrollArea const& area, Point point)
		{
			if (!motion_->drag) return;
			auto travel = area.track.height - area.thumb.height;
			auto delta = point.y - area.track.y - motion_->drag->grip;
			jump(travel > 0 ? area.maximum * delta / travel : 0., area.maximum);
		}
		void release() const
		{
			motion_->drag.reset();
		}

	private:
		struct Drag
		{
			double grip;
		};
		struct Curve
		{
			Time time;
			double duration, from, to, control;
		};
		struct Sample
		{
			double y, speed;
		};

		Sample sample(Time now)
		{
			if (!motion_->curve) return {offset_(), 0};
			auto c = *motion_->curve;
			double t = std::chrono::duration<double>(now - c.time).count() / c.duration;
			if (t >= 1)
			{
				motion_->curve.reset();
				return {c.to, 0};
			}
			auto bezier = [](double u, double a, double b)
			{
				double v = 1 - u;
				return u * (3 * v * v * a + u * (3 * v * b + u));
			};
			auto derivative = [](double u, double a, double b)
			{
				double v = 1 - u;
				return 3 * (a * v * v + 2 * (b - a) * u * v + (1 - b) * u * u);
			};
			t = std::max(0., t);
			auto u = t;
			for (int i = 0; i < 4; ++i) u -= (bezier(u, .42, .58) - t) / derivative(u, .42, .58);
			auto slope = derivative(u, c.control, 1.) / derivative(u, .42, .58);
			return {std::lerp(c.from, c.to, bezier(u, c.control, 1.)), (c.to - c.from) * slope / c.duration};
		}

		Observable<double> offset_;
		struct Motion
		{
			std::optional<Curve> curve;
			std::optional<Drag> drag;
			detail::Source requests;
			std::uint64_t ticket{};
			std::optional<std::uint64_t> destination;
		};
		std::shared_ptr<Motion> motion_;
		struct Observer
		{
			Changed changed;
			std::shared_ptr<Observer> previousObserver;
			std::optional<ScrollGeometry> previous{};
			void publish(ScrollGeometry const& geometry)
			{
				if (previous == geometry) return;
				previous = geometry;
				if (previousObserver) previousObserver->publish(geometry);
				changed(geometry);
			}
		};
		std::shared_ptr<Observer> observer_;
	};

} // namespace retinue::ui
