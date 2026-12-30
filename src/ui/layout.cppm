module;

#include <cstddef>
#include <cstdint>
#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

export module retinue.layout;
export import retinue.ui;
import retinue.compute;

export namespace retinue::ui
{

	struct Placed;
	using Layout = std::shared_ptr<Placed const>;

	struct Target
	{
		std::uint64_t owner;
		std::size_t site;
		Handler handler;
		bool operator==(Target const&) const = default;
		[[nodiscard]] bool focusable() const
		{
			return handler.role == Role::button || handler.role == Role::editor;
		}
	};

	struct Control
	{
		Target target;
		Rect visible;
		Point origin;
		std::shared_ptr<FieldLayout const> field{};

		[[nodiscard]] std::optional<Rect> caret() const
		{
			if (!field) return {};
			auto box = field->caret.offset(origin).intersect(visible);
			if (box.empty()) return {};
			return box;
		}
		bool place(TextInput const& edit, Point point, bool extend = false) const
		{
			return field && edit.point(*field, {point.x - origin.x, point.y - origin.y}, extend);
		}
	};

	struct Pick
	{
		std::optional<Control> control;
		std::optional<ScrollArea> scroll;
		std::vector<Action> regions{};
		std::optional<HoverAnchor> anchor{};
		Action raise{};
	};

	struct KeyboardPath
	{
		std::optional<Control> next;
		std::optional<ScrollArea> scroll;
	};

	struct ScrollRoute
	{
		std::shared_ptr<ScrollArea const> area;
		std::size_t child;
		Target thumb;
		bool transparent{};
	};

	struct ChildRoute
	{
		std::size_t index;
		Target gate{};
		ir::HitTesting::Mode mode;
		ChildRoute(std::size_t index, Target gate = {}, ir::HitTesting::Mode mode = ir::HitTesting::Mode::normal)
			: index(index), gate(gate), mode(mode)
		{
		}
	};

	struct ContextRoute
	{
		Target target;
		std::size_t first;
	};

	struct Route
	{
		Rect bounds;
		std::variant<Target, ChildRoute, ScrollRoute, ir::ScrollTarget, ContextRoute> target;
		Point origin;
		std::shared_ptr<FieldLayout const> field{};
	};

	struct Routes
	{
		Rect bounds;
		std::vector<Route> entries;
		bool needsPublication{};
	};

	struct Exit
	{
		std::size_t instruction;
		ir::VisualKey key;
		paint::Scene ink;
		Point origin;
		Point end;
		double alpha;
		bool fade;
	};

	struct Effects
	{
		std::vector<double> alpha;
		std::vector<double> opacity;
		std::vector<Exit> exits;
	};

	struct RegionBounds
	{
		std::string_view name;
		Rect bounds, visible;
	};

	// A placement is immutable from completion onwards. Input always uses the
	// layout of the last accepted image, never the tree being measured.
	struct Placed : ir::Dimensions
	{
		paint::Scene ink;
		std::vector<Layout> children;
		std::shared_ptr<Routes const> routes;
		std::shared_ptr<Effects const> effects;

		[[nodiscard]] Rect hit_bounds() const
		{
			return routes ? routes->bounds : Rect{};
		}
		[[nodiscard]] std::vector<Rect> input_regions() const;
		[[nodiscard]] std::vector<RegionBounds> inspect() const;
		bool publishScroll(ViewTree const&, std::optional<Action> focus = {}) const;
		[[nodiscard]] Pick pick(Point point) const;
		[[nodiscard]] Pick contextAt(Point point) const;
		[[nodiscard]] Pick locate(Target const&) const;
		[[nodiscard]] std::optional<Control> focusTarget(Action) const;
		[[nodiscard]] std::optional<Control> tab(std::optional<Target> from, bool reverse) const;
		[[nodiscard]] KeyboardPath keyboard(std::optional<Target> from, bool reverse = false) const;
		[[nodiscard]] std::optional<Action> hit(Point point) const
		{
			auto result = pick(point);
			if (result.control) return result.control->target.handler.action;
			return {};
		}
		[[nodiscard]] std::optional<ScrollArea> scroll_at(Point point) const
		{
			return pick(point).scroll;
		}
	};

	[[nodiscard]] compute::Product<Layout> arrange(
		compute::Graph&, ir::Snapshot, Proposal, Fonts fonts = {}, Layout previous = {});

	struct Transaction
	{
		Time time = std::chrono::steady_clock::now();
		std::optional<Animation> animation;
		bool reduced_motion{};
	};

	struct Tracks;

	struct Interval
	{
		Time start;
		std::chrono::milliseconds duration;
		std::shared_ptr<Tracks const> tracks;
	};

	struct Presentation
	{
		Layout destination;
		Layout visible;
		std::optional<Interval> interval;
	};

	[[nodiscard]] Result<Presentation> sample(Presentation const&, Layout destination, Transaction);

} // namespace retinue::ui

namespace retinue::ui
{
	Status record_products(Placed& out, std::uint8_t demand);
}
