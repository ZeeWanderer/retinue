module;

#include <array>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

export module retinue.ui:program;
export import retinue.scene;

export namespace retinue::ui
{

	using paint::Color;
	using paint::Interpolation;
	using paint::Point;
	using paint::Rect;

	struct Size
	{
		double width{}, height{};
		bool operator==(Size const&) const = default;
	};

	using Fonts = std::shared_ptr<std::vector<std::vector<paint::Face>> const>;
	struct Geometry
	{
		Size size;
		Point offset;
	};

	struct Metrics
	{
		struct Baselines
		{
			double first = std::numeric_limits<double>::infinity();
			double last = -std::numeric_limits<double>::infinity();
			bool operator==(Baselines const&) const = default;

			void include(Baselines other, double y)
			{
				first = std::min(first, other.first + y);
				last = std::max(last, other.last + y);
			}
		};
		Baselines baselines;
		// A fitting region has one range of candidates. Keep the choice in
		// the measurement, not the program: resizing alone can change it.
		std::size_t selected = SIZE_MAX;
		struct Label
		{
			paint::Text text;
			std::optional<double> width;
			bool natural{};
		};
		std::vector<Geometry> boxes;
		std::vector<Point> offsets;
		std::vector<Label> labels;
	};

	struct Proposal
	{
		std::optional<double> width, height;
		bool baselines{};
		bool operator==(Proposal const&) const = default;
	};

	struct GridRange
	{
		std::size_t first, end;
		bool operator==(GridRange const&) const = default;
	};

	namespace detail
	{
		struct GridRows
		{
			double top, pitch, gap;
			std::size_t columns, count;
			bool operator==(GridRows const&) const = default;
			GridRange visible(double start, double end) const
			{
				auto index = [&](double row)
				{
					return std::min(count, std::size_t(std::max(0., row)) * columns);
				};
				// The first cell must end after start, not just have a gap there.
				auto first = index(std::floor((start - top + gap) / pitch));
				if (end <= start) return {first, first};
				return {first, std::max(first, index(std::ceil((end - top) / pitch)))};
			}
		};
	} // namespace detail

	enum class Edge : unsigned
	{
		top = 1,
		trailing = 2,
		bottom = 4,
		leading = 8,
		horizontal = 10,
		vertical = 5,
		all = 15
	};
	constexpr Edge operator|(Edge a, Edge b)
	{
		return Edge(unsigned(a) | unsigned(b));
	}
	constexpr bool has(Edge set, Edge edge)
	{
		return (unsigned(set) & unsigned(edge)) == unsigned(edge);
	}

	struct EdgeInsets
	{
		double top{}, trailing{}, bottom{}, leading{};
		bool operator==(EdgeInsets const&) const = default;
	};

	enum class HorizontalAlignment
	{
		leading,
		center,
		trailing
	};
	enum class VerticalAlignment
	{
		top,
		center,
		bottom,
		firstTextBaseline,
		lastTextBaseline
	};
	constexpr double alignmentFraction(HorizontalAlignment edge)
	{
		return edge == HorizontalAlignment::center ? .5 : edge == HorizontalAlignment::trailing ? 1 : 0;
	}
	constexpr double alignmentFraction(VerticalAlignment edge)
	{
		return edge == VerticalAlignment::center ? .5 : edge == VerticalAlignment::top ? 0 : 1;
	}
	struct PopoverPlacement
	{
		Rect anchor;
		HorizontalAlignment alignment = HorizontalAlignment::leading;
		double gap{};
		bool operator==(PopoverPlacement const&) const = default;

		// Return the usable viewport as well as its origin: a scrolling popover
		// can shrink to the larger side without covering the control that opened it.
		[[nodiscard]] Rect resolve(Rect bounds, Size preferred) const
		{
			auto w = std::clamp(preferred.width, 0., bounds.width);
			auto x = anchor.x + (anchor.width - w) * alignmentFraction(alignment);
			auto below = std::clamp(anchor.bottom() + gap, bounds.y, bounds.bottom());
			auto above = std::clamp(anchor.y - gap, bounds.y, bounds.bottom());
			auto down = bounds.bottom() - below, up = above - bounds.y;
			bool flip = down < preferred.height && up > down;
			auto h = std::clamp(preferred.height, 0., flip ? up : down);
			return {std::clamp(x, bounds.x, bounds.right() - w), flip ? above - h : below, w, h};
		}
	};

	struct Alignment
	{
		HorizontalAlignment horizontal = HorizontalAlignment::center;
		VerticalAlignment vertical = VerticalAlignment::center;
		static const Alignment topLeading, top, topTrailing, leading, center, trailing, bottomLeading, bottom,
			bottomTrailing;
		bool operator==(Alignment const&) const = default;
	};

	inline constexpr Alignment Alignment::topLeading{HorizontalAlignment::leading, VerticalAlignment::top};
	inline constexpr Alignment Alignment::top{.vertical = VerticalAlignment::top};
	inline constexpr Alignment Alignment::topTrailing{HorizontalAlignment::trailing, VerticalAlignment::top};
	inline constexpr Alignment Alignment::leading{HorizontalAlignment::leading};
	inline constexpr Alignment Alignment::center{};
	inline constexpr Alignment Alignment::trailing{HorizontalAlignment::trailing};
	inline constexpr Alignment Alignment::bottomLeading{HorizontalAlignment::leading, VerticalAlignment::bottom};
	inline constexpr Alignment Alignment::bottom{.vertical = VerticalAlignment::bottom};
	inline constexpr Alignment Alignment::bottomTrailing{HorizontalAlignment::trailing, VerticalAlignment::bottom};

	struct Action
	{
		std::uint64_t command;
		std::uint64_t subject{};
		bool operator==(Action const&) const = default;
	};

	enum class Role
	{
		button,
		pointer,
		editor,
		thumb,
		hover,
		anchor,
		continuation,
		context,
		geometry
	};

	enum class ContentShape
	{
		rectangle,
		circle
	};

	struct HoverAnchor
	{
		Action action;
		Rect visible;
		bool continuation{};
		bool operator==(HoverAnchor const&) const = default;
	};

	struct Handler
	{
		Action action;
		Role role = Role::button;
		bool has_menu{};
		ContentShape shape{};
		double dragDistance = -1;
		double scale = 1;
		bool passive() const
		{
			return role == Role::hover || role == Role::anchor || role == Role::continuation || role == Role::geometry;
		}
		bool operator==(Handler const&) const = default;
	};

	struct Selection
	{
		std::uint32_t anchor{}, cursor{};
		bool operator==(Selection const&) const = default;
		[[nodiscard]] std::uint32_t begin() const
		{
			return std::min(anchor, cursor);
		}
		[[nodiscard]] std::uint32_t end() const
		{
			return std::max(anchor, cursor);
		}
		[[nodiscard]] bool empty() const
		{
			return anchor == cursor;
		}
	};

	struct FieldLayout
	{
		paint::Text text;
		Point offset;
		Rect caret;
		std::uint64_t revision;
		bool marked;
	};

	using Time = std::chrono::steady_clock::time_point;

	enum class Curve
	{
		linear,
		ease_out,
		ease_in_out,
		spring
	};

	struct Animation
	{
		std::chrono::milliseconds duration{180};
		Curve curve = Curve::ease_in_out;
		bool initial{};
		[[nodiscard]] double progress(std::chrono::duration<double> elapsed) const
		{
			if (duration.count() <= 0 || elapsed >= duration) return 1;
			double t = std::max(0., elapsed / duration);
			switch (curve)
			{
			case Curve::linear: return t;
			case Curve::spring: return 1 - (1 + 10 * t) * std::exp(-10 * t);
			case Curve::ease_out: return 1 - (1 - t) * (1 - t) * (1 - t);
			case Curve::ease_in_out: return t * t * (3 - 2 * t);
			}
			return t;
		}
		// Response is the undamped period. Sample through ten time constants.
		static constexpr Animation spring(std::chrono::milliseconds response)
		{
			auto span = std::chrono::round<std::chrono::milliseconds>(response * (5. / std::numbers::pi));
			return {span, Curve::spring};
		}
		bool operator==(Animation const&) const = default;
	};

	struct Transition
	{
		struct Effect
		{
			Point offset{};
			bool fade = true;
			bool operator==(Effect const&) const = default;
		};
		Effect insertion{};
		Effect removal = insertion;
		bool operator==(Transition const&) const = default;
	};

	template <class CrossAxis>
	struct Stack
	{
		double spacing{};
		CrossAxis alignment = CrossAxis::center;
		bool operator==(Stack const&) const = default;
	};

	enum class Axis
	{
		horizontal,
		vertical,
		both
	};

	struct GridOptions
	{
		double horizontalSpacing{}, verticalSpacing{};
		VerticalAlignment alignment = VerticalAlignment::center;
		std::vector<HorizontalAlignment> columns;
		std::optional<std::size_t> flexibleColumn;
		bool operator==(GridOptions const&) const = default;
	};

	struct FlexibleSlot
	{
		double minimum{}, maximum = std::numeric_limits<double>::infinity();
		double layoutPriority{};
		Alignment alignment{};
		bool operator==(FlexibleSlot const&) const = default;
	};

	template <class CrossAxis>
	struct Flow
	{
		double spacing{};
		double lineSpacing{};
		CrossAxis alignment = CrossAxis::center;
		bool operator==(Flow const&) const = default;
	};

	enum class DecorationKind
	{
		background,
		overlay,
		mask
	};
	enum class TruncationMode
	{
		none,
		tail
	};

	struct Typeface
	{
		double size = 14;
		paint::TextInk color{0xffffffff};
		std::size_t family{};
		bool wrap{};
		double minimum_scale = 1;
		TruncationMode truncation = TruncationMode::none;
		HorizontalAlignment alignment = HorizontalAlignment::leading;
		bool operator==(Typeface const&) const = default;
	};

	struct ContentWidth
	{
		double minimum{}, maximum = std::numeric_limits<double>::infinity(), extra{};
		bool operator==(ContentWidth const&) const = default;
	};

	struct ScrollIndicator
	{
		Color background{};
		double minimumLength{20}, trailingInset{};
		bool rounded{true}, jumpToClick{};
		Color topShadow{}, bottomShadow{};
		bool operator==(ScrollIndicator const&) const = default;
	};

	struct GridLayout
	{
		Size viewport;
		Size minimum_cell;
		Size gap;
		EdgeInsets inset;
		double track = 8;
		Color thumb{0x90ffffff};
		ScrollIndicator indicator{};
		bool operator==(GridLayout const&) const = default;
	};

	enum class ScrollFit
	{
		limit,
		proposal,
		overflow // Fit the proposal, but do not capture scrolling when the content fits.
	};

	struct ScrollLayout
	{
		Size limit;
		double track = 8;
		Color thumb{0x90ffffff};
		ScrollIndicator indicator{};
		bool fillHeight{};
		ScrollFit fit{};
		bool operator==(ScrollLayout const&) const = default;
	};

	struct ScrollArea
	{
		Rect viewport;
		Point translation;
		double offset{}, maximum{};
		Rect track, thumb;
		Action action;
		Color color;
		ScrollIndicator indicator{};
		double scale = 1;
		double content_height{};
		std::uint64_t reveal{};
		std::optional<detail::GridRows> grid{};
		Rect grab_bounds() const
		{
			return indicator.jumpToClick && !thumb.empty() ? track : thumb;
		}
		bool operator==(ScrollArea const&) const = default;
	};

	namespace ir
	{

		struct Prerequisite;
		using Measured = std::shared_ptr<Prerequisite const>;
		// The prefix is measured before the last, size-dependent child is mounted.
		struct Arrangement
		{
			std::vector<Measured> measured;
			std::vector<Point> origins;
			Size size;
			Proposal remainder;
			bool operator==(Arrangement const&) const = default;
		};

		struct Row
		{
			Stack<VerticalAlignment> style;
			bool operator==(Row const&) const = default;
		};
		struct Column
		{
			Stack<HorizontalAlignment> style;
			std::optional<double> scroll_limit{};
			bool operator==(Column const&) const = default;
		};
		struct Lines
		{
			double spacing, lineSpacing;
			bool horizontal;
			double alignment;
			bool operator==(Lines const&) const = default;
		};
		struct Offset
		{
			Point delta;
			bool operator==(Offset const&) const = default;
		};
		struct Ideal
		{
			bool horizontal, vertical;
			bool operator==(Ideal const&) const = default;
		};
		struct Layers
		{
			Alignment alignment;
			bool operator==(Layers const&) const = default;
		};
		struct Decoration
		{
			DecorationKind kind;
			Alignment alignment;
			bool operator==(Decoration const&) const = default;
		};
		struct Frame
		{
			// Equal bounds encode a fixed frame without another instruction or a
			// larger operand. An unconstrained stack axis remains intrinsic.
			struct Axis
			{
				double minimum, maximum;
				bool operator==(Axis const&) const = default;
				double fit(double extent) const
				{
					return std::min(maximum, std::max(minimum, extent));
				}
				std::optional<double> offer(std::optional<double> proposal) const
				{
					if (proposal) return fit(*proposal);
					if (std::isfinite(maximum)) return maximum;
					return {};
				}
			};
			Axis width, height;
			Alignment alignment;
			bool operator==(Frame const&) const = default;
		};
		struct Anchored
		{
			PopoverPlacement placement;
			Size area;
			double inset;
			bool operator==(Anchored const&) const = default;
			Rect bounds() const
			{
				auto x = std::clamp(inset, 0., area.width / 2), y = std::clamp(inset, 0., area.height / 2);
				return {x, y, area.width - 2 * x, area.height - 2 * y};
			}
		};
		struct Position
		{
			Point center;
			Size area;
			bool operator==(Position const&) const = default;
		};
		struct Reveal
		{
			double amount;
			VerticalAlignment edge;
			bool operator==(Reveal const&) const = default;
		};
		struct Backdrop
		{
			Color color;
			double radius;
			EdgeInsets inset{};
			bool operator==(Backdrop const&) const = default;
		};
		struct Border
		{
			Color color;
			double width, radius;
			bool operator==(Border const&) const = default;
		};
		struct InnerShadow
		{
			Color color;
			double blur, spread, radius;
			bool operator==(InnerShadow const&) const = default;
		};
		struct Opacity
		{
			double value;
			bool operator==(Opacity const&) const = default;
		};
		struct Clip
		{
			Edge edges{Edge::all};
			bool operator==(Clip const&) const = default;
		};
		struct HitTesting
		{
			enum class Mode
			{
				normal,
				passThrough,
				disabled,
				raise,
				dismiss,
				section,
				primarySection
			};
			Mode mode;
			Action action{};
			static bool section(Mode m)
			{
				return m == Mode::section || m == Mode::primarySection;
			}
			bool operator==(HitTesting const&) const = default;
		};
		struct Space
		{
			double minimum;
			bool operator==(Space const&) const = default;
		};
		struct Vector
		{
			paint::Path path;
			Color color;
			double stroke{};
			bool operator==(Vector const&) const = default;
		};
		struct Fill
		{
			Color color;
			double radius;
			bool circle{};
			bool operator==(Fill const&) const = default;
		};
		struct Label
		{
			std::string text;
			Typeface style;
		};
		struct Field
		{
			Label label;
			Action action;
			Selection selection;
			std::optional<Selection> marked;
			std::uint64_t revision;
			Color highlight;
			bool focused;
			std::optional<ContentWidth> fit{};
			double textTop(paint::TextLine const& line, double height, double textHeight) const
			{
				if (!label.style.wrap) return (height - line.height) * .5;
				return focused ? -std::clamp(line.top + line.height - height, 0., std::max(0., textHeight - height)) :
				                 0.;
			}
		};
		struct Drawing
		{
			Size size;
			paint::Scene scene;
		};
		struct Picture
		{
			enum class Sizing
			{
				intrinsic,
				stretch,
				fit
			};
			std::optional<paint::Asset> image;
			Sizing sizing{};
			Interpolation interpolation{};
			double intrinsicScale = 1;
		};
		struct Mount
		{
			std::size_t index, count = 1;
			std::shared_ptr<Transition const> custom{};

			Transition const& transition() const
			{
				static constexpr Transition implicit{};
				return custom ? *custom : implicit;
			}
			void set_transition(Transition value)
			{
				custom = value == Transition{} ? nullptr : std::make_shared<Transition const>(value);
			}
			bool operator==(Mount const& other) const
			{
				return index == other.index && count == other.count &&
				       (custom == other.custom || transition() == other.transition());
			}
			struct Range
			{
				std::size_t index, count;
			};
			Range visible(Metrics const& layout) const
			{
				return layout.selected == SIZE_MAX ? Range{index, count} : Range{layout.selected, 1};
			}
		};
		struct Table
		{
			GridOptions style;
			std::vector<std::size_t> ends;
			bool operator==(Table const&) const = default;
		};
		struct Guide
		{
			VerticalAlignment alignment;
			double distance;
			bool operator==(Guide const&) const = default;
		};
		struct Fit
		{
			Axis axis;
			bool operator==(Fit const&) const = default;
		};
		struct Matrix
		{
			Size cell;
			Size gap;
			std::size_t columns;
			std::size_t first{};
			bool operator==(Matrix const&) const = default;
			bool same_geometry(Matrix const& other) const
			{
				return cell == other.cell && gap == other.gap && columns == other.columns;
			}
		};
		struct ScrollTarget
		{
			std::uint64_t id;
			bool operator==(ScrollTarget const&) const = default;
		};

		struct Viewport
		{
			std::shared_ptr<ScrollArea const> area;
			enum class Sizing
			{
				precomputed,
				intrinsic,
				bounded,
				overflow,
				fill
			};
			Sizing sizing{Sizing::precomputed};
		};

		inline auto scroll_area(ScrollLayout layout, Action binding, double offset, double content, Point start = {},
			double scale = 1, std::uint64_t reveal = 0, std::optional<detail::GridRows> grid = {})
		{
			auto [w, h] = layout.limit;
			double track = std::min(layout.track, w);
			double maximum = std::max(0., content - h);
			double y = std::clamp(offset, 0., maximum);
			auto x = std::max(0., w - track - layout.indicator.trailingInset);
			double extent = maximum > 0 ? std::min(h, std::max(layout.indicator.minimumLength, h * h / content)) : 0;
			double cursor = maximum > 0 ? (h - extent) * (y / maximum) : 0;
			return std::make_shared<ScrollArea const>(
				ScrollArea{{0, 0, w - track, h}, {start.x, start.y - y}, y, maximum, {x, 0, track, h},
					{x, cursor, track, extent}, binding, layout.thumb, layout.indicator, scale, content, reveal, grid});
		}

		// A program is shared by every instance of the structural type, independent
		// of its values, its address and how many children are in each dynamic range.
		using Kinds = std::tuple<Row, Column, Layers, Decoration, Frame, EdgeInsets, Backdrop, Border, Opacity, Clip,
			Handler, ScrollTarget, Space, Fill, Label, Picture, Mount, Matrix, Viewport, Field, HitTesting, Vector,
			Lines, Offset, Ideal, InnerShadow, Position, Reveal, Anchored, Arrangement, Drawing, FlexibleSlot, Table,
			Guide, Fit>;

		template <class T, std::size_t I = 0>
		consteval std::uint8_t kind()
		{
			if constexpr (std::is_same_v<T, std::tuple_element_t<I, Kinds>>) return I;
			else return kind<T, I + 1>();
		}

		enum Use : std::uint8_t
		{
			measure = 1,
			place = 2,
			ink = 4,
			routes = 8,
			mounts = 16,
			behavior = 32
		};

		template <class T>
		consteval std::uint8_t uses()
		{
			if constexpr (std::is_same_v<T, Mount>) return measure | place | ink | routes | mounts;
			if constexpr (std::is_same_v<T, Handler> || std::is_same_v<T, HitTesting>) return routes;
			if constexpr (std::is_same_v<T, ScrollTarget>) return routes;
			if constexpr (std::is_same_v<T, Backdrop> || std::is_same_v<T, Border> || std::is_same_v<T, InnerShadow> ||
						  std::is_same_v<T, Fill> || std::is_same_v<T, Vector>)
				return ink;
			if constexpr (std::is_same_v<T, Offset> || std::is_same_v<T, Clip> || std::is_same_v<T, Opacity>)
				return ink | routes;
			if constexpr (std::is_same_v<T, Viewport>) return measure | place | ink | routes;
			if constexpr (std::is_same_v<T, Field>) return measure | ink | routes;
			if constexpr (std::is_same_v<T, Label> || std::is_same_v<T, Picture> || std::is_same_v<T, Drawing>)
				return measure | ink;
			return measure | place;
		}

		template <class T>
		std::uint8_t changed(T const& a, T const& b)
		{
			return a == b ? 0 : uses<T>();
		}

		inline bool same_text_metrics(Label const& a, Label const& b)
		{
			return a.style.family == b.style.family && a.style.size == b.style.size && a.style.wrap == b.style.wrap &&
			       a.style.minimum_scale == b.style.minimum_scale && a.style.truncation == b.style.truncation &&
			       a.style.alignment == b.style.alignment && a.text == b.text;
		}

		inline std::uint8_t changed(Label const& a, Label const& b)
		{
			if (!same_text_metrics(a, b)) return measure | ink;
			return a.style.color == b.style.color ? 0 : ink;
		}

		inline std::uint8_t changed(Field const& a, Field const& b)
		{
			auto mask = changed(a.label, b.label);
			if (a.fit != b.fit) mask |= measure | ink | routes;
			if (a.selection != b.selection || a.marked != b.marked || a.focused != b.focused) mask |= ink | routes;
			if (a.highlight != b.highlight) mask |= ink;
			if (a.revision != b.revision || a.action != b.action) mask |= routes;
			return mask;
		}

		inline std::uint8_t changed(Drawing const& a, Drawing const& b)
		{
			if (a.size != b.size) return measure | ink;
			return a.scene == b.scene ? 0 : ink;
		}

		inline std::uint8_t changed(Picture const& a, Picture const& b)
		{
			if (a.sizing != b.sizing) return measure | ink;
			bool intrinsic = a.sizing == Picture::Sizing::intrinsic;
			if (intrinsic && a.intrinsicScale != b.intrinsicScale) return measure | ink;
			if (!a.image && !b.image) return 0;
			if (!a.image || !b.image) return intrinsic ? measure | ink : ink;
			if (*a.image == *b.image && a.interpolation == b.interpolation) return 0;
			if (intrinsic && (a.image->width() != b.image->width() || a.image->height() != b.image->height()))
				return measure | ink;
			return ink;
		}

		inline std::uint8_t changed(Matrix const& a, Matrix const& b)
		{
			if (!a.same_geometry(b)) return uses<Matrix>();
			// The absolute index helps match children, not place them in the local matrix.
			return a.first == b.first ? 0 : behavior;
		}

		inline std::uint8_t changed(Viewport const& a, Viewport const& b)
		{
			if (a.sizing != b.sizing) return uses<Viewport>();
			if (a.area == b.area) return 0;
			if (!a.area || !b.area) return uses<Viewport>();
			if (*a.area == *b.area) return 0;
			if (a.area->viewport != b.area->viewport || a.area->track != b.area->track) return uses<Viewport>();
			if (a.area->reveal != b.area->reveal || a.area->grid != b.area->grid)
			{
				auto previous = *a.area;
				previous.reveal = b.area->reveal;
				previous.grid = b.area->grid;
				if (previous == *b.area) return routes;
			}
			return ink | routes;
		}

		inline std::uint8_t changed(Opacity a, Opacity b)
		{
			if (a.value == b.value) return 0;
			return (a.value == 0) == (b.value == 0) ? ink : ink | routes;
		}

		inline std::uint8_t changed(Mount const& a, Mount const& b)
		{
			if (a.index != b.index || a.count != b.count) return uses<Mount>();
			return a == b ? 0 : behavior;
		}

		struct Instruction
		{
			std::uint32_t end;
			std::uint16_t label;
			std::uint8_t opcode;
			std::uint8_t reads;
		};

		struct Operand
		{
			std::uint8_t opcode;
			void const* address;
			template <class T>
			T const* get() const
			{
				return opcode == kind<T>() ? static_cast<T const*>(address) : nullptr;
			}
			Label const* label() const
			{
				if (auto field = get<Field>()) return &field->label;
				return get<Label>();
			}
		};

		struct Step
		{
			Operand op;
			std::uint32_t end;
			std::uint8_t reads;
		};

		// The projection visits only constraint-changing ancestors of a mount.
		// Its operand indices refer to the original program, not a second binding set.
		struct Constraint
		{
			std::uint16_t instruction, end;
		};

		constexpr bool constrains(std::uint8_t op)
		{
			return op == kind<Row>() || op == kind<Column>() || op == kind<Lines>() || op == kind<Viewport>() ||
			       op == kind<Matrix>() || op == kind<Frame>() || op == kind<EdgeInsets>() || op == kind<Ideal>() ||
			       op == kind<Anchored>() || op == kind<FlexibleSlot>() || op == kind<Table>() || op == kind<Fit>();
		}

		template <std::size_t N>
		consteval auto projection(std::array<Instruction, N> const& instructions, auto& result)
		{
			std::size_t used = 0;
			auto visit = [&](this auto const& self, std::size_t i) -> void
			{
				auto op = instructions[i];
				if (!(op.reads & mounts)) return;
				auto slot = used;
				bool emit = op.opcode == kind<Mount>() || constrains(op.opcode);
				if (emit) ++used;
				for (auto j = i + 1; j < op.end; j = instructions[j].end) self(j);
				if (emit && !result.empty()) result[slot] = {std::uint16_t(i), std::uint16_t(used)};
			};
			visit(0);
			return used;
		}

		struct Landmark
		{
			std::string_view name;
			std::uint16_t slot;
		};

		// A proposal axis can be consumed here, forwarded to mounts, or cut
		// entirely. Join the paths conservatively when siblings share a body.
		struct Axes
		{
			bool width{}, height{};
			constexpr void include(Axes other)
			{
				width |= other.width;
				height |= other.height;
			}
			bool accepts(Proposal const& a, Proposal const& b) const
			{
				return (!width || a.width == b.width) && (!height || a.height == b.height);
			}
		};

		struct ProposalInputs
		{
			Axes local{}, forwarded{};
			constexpr void include(ProposalInputs other)
			{
				local.include(other.local);
				forwarded.include(other.forwarded);
			}
			constexpr void cut(bool width, bool height)
			{
				if (width) local.width = forwarded.width = false;
				if (height) local.height = forwarded.height = false;
			}
		};

		// Sites are local to a single compiled shape. Above the inline limit the
		// product mask is still exact; consumers use ordinary product recording.
		struct Delta
		{
			std::uint64_t sites{};
			std::uint8_t mask{};

			void add(std::size_t site, std::uint8_t products)
			{
				if (!products) return;
				mask |= products;
				sites |= site < 64 ? std::uint64_t{1} << site : ~std::uint64_t{};
			}
		};

		// A local span in painter order. Elided unary ancestors contribute only
		// their measured offsets [first, instruction), never another operand.
		struct PaintStep
		{
			enum class Kind : std::uint8_t
			{
				draw,
				mount,
				translate,
				input,
				group
			};
			std::uint16_t instruction, first, end;
			Kind kind;
			std::uint8_t products;
		};

		struct PaintPlan
		{
			std::span<PaintStep const> steps;
			std::uint64_t colors{};
			bool forwards{};
		};

		consteval auto paint_projection(std::span<Instruction const> code, std::span<PaintStep> steps)
		{
			constexpr auto products = []<class... T>(std::tuple<T...>*)
			{
				return std::array{uses<T>()...};
			}(static_cast<Kinds*>(nullptr));
			using Kind = PaintStep::Kind;
			std::size_t used{};
			auto visit = [&](this auto const& self, std::size_t i, std::size_t first) -> void
			{
				auto node = code[i];
				auto op = node.opcode;
				if (!(node.reads & (ink | routes))) return;
				auto emit = [&](Kind action, std::uint8_t reads)
				{
					auto slot = used++;
					if (!steps.empty())
						steps[slot] = {std::uint16_t(i), std::uint16_t(first), std::uint16_t(used), action, reads};
				};
				// These bind their own internal paint and route order.
				if (op == kind<Decoration>() || op == kind<Viewport>() || op == kind<Field>())
				{
					emit(Kind::group, ink | routes);
					return;
				}
				bool post = op == kind<Border>() || op == kind<InnerShadow>();
				bool input = op == kind<Handler>() || op == kind<HitTesting>() || op == kind<ScrollTarget>();
				bool group = op == kind<Clip>() || op == kind<Opacity>();
				// Fold unary layout chains into their next live slot. A branch
				// shares its translation; a root has no enclosing placement.
				bool branch = i + 1 < node.end && code[i + 1].end < node.end;
				bool shift = op == kind<Offset>() || (branch && i != 0);
				auto slot = used;
				if (group) emit(Kind::group, ink | routes);
				else if (shift) emit(Kind::translate, node.reads & (ink | routes));
				else if (input) emit(Kind::input, routes);
				else if (op == kind<Mount>()) emit(Kind::mount, ink | routes);
				else if (!post && (products[op] & ink)) emit(Kind::draw, ink);
				for (auto j = i + 1; j < node.end; j = code[j].end) self(j, group || shift || branch ? j : first);
				if ((group || shift || input) && !steps.empty()) steps[slot].end = std::uint16_t(used);
				if (post) emit(Kind::draw, ink);
			};
			visit(0, 0);
			return used;
		}

		consteval PaintPlan paint_plan(std::span<Instruction const> code, std::span<PaintStep const> steps)
		{
			using Kind = PaintStep::Kind;
			PaintPlan plan{steps};
			bool direct = code.size() <= 64;
			std::size_t paints{};
			for (auto step : steps)
			{
				if (!(step.products & ink)) continue;
				if (step.kind == Kind::translate) continue;
				// A translation can still resolve to zero. Groups and other
				// producers always rule out forwarding, even if later elided.
				plan.forwards = ++paints == 1 && step.kind == Kind::mount;
				auto op = code[step.instruction].opcode;
				if (direct && step.kind == Kind::draw &&
					(op == kind<Fill>() || op == kind<Label>() || op == kind<Backdrop>() || op == kind<Border>()))
					plan.colors |= std::uint64_t{1} << step.instruction;
				else direct = false;
			}
			if (!direct) plan.colors = 0;
			return plan;
		}

		struct Body
		{
			std::span<Instruction const> code;
			std::span<Constraint const> constraints;
			std::span<void const* const> values;
			std::uint16_t label_count;
			ProposalInputs inputs;

			[[nodiscard]] Delta difference(Body const& old) const
			{
				if (this == &old) return {};
				if (schema_ != old.schema_) return {~std::uint64_t{}, measure | place | ink | routes | mounts};
				return schema_->compare(*this, old);
			}
			[[nodiscard]] std::span<std::uint16_t const> motion_sites() const
			{
				return schema_->motion;
			}
			[[nodiscard]] PaintPlan const& paint() const
			{
				return schema_->paint;
			}
			[[nodiscard]] std::span<Landmark const> landmarks() const
			{
				return schema_->landmarks;
			}

			[[nodiscard]] bool empty() const
			{
				return code.empty();
			}
			[[nodiscard]] std::size_t size() const
			{
				return code.size();
			}
			[[nodiscard]] Step operator[](std::size_t index) const
			{
				auto item = code[index];
				return {{item.opcode, values[index]}, item.end, item.reads};
			}

		protected:
			struct Schema
			{
				Delta (*compare)(Body const&, Body const&);
				std::span<Landmark const> landmarks;
				std::span<std::uint16_t const> motion;
				PaintPlan const& paint;
			};
			explicit Body(Schema const& schema) : schema_(&schema) {}
			Body(Body const&) = delete;

		private:
			Schema const* schema_;
		};

		// Materialize lengths in surface coordinates as we bind each operand. Device
		// scale belongs to painting. Grid geometry is already resolved by virtualization.
		inline void resolve(EdgeInsets& v, double s)
		{
			v.top *= s;
			v.trailing *= s;
			v.bottom *= s;
			v.leading *= s;
		}
		inline void resolve(Row& v, double s)
		{
			v.style.spacing *= s;
		}
		inline void resolve(Column& v, double s)
		{
			v.style.spacing *= s;
			if (v.scroll_limit) *v.scroll_limit *= s;
		}
		inline void resolve(Lines& v, double s)
		{
			v.spacing *= s;
			v.lineSpacing *= s;
		}
		inline void resolve(Offset& v, double s)
		{
			v.delta.x *= s;
			v.delta.y *= s;
		}
		inline void resolve(Anchored& v, double s)
		{
			auto& r = v.placement.anchor;
			r = {r.x * s, r.y * s, r.width * s, r.height * s};
			v.placement.gap *= s;
			v.area.width *= s;
			v.area.height *= s;
			v.inset *= s;
		}
		inline void resolve(Position& v, double s)
		{
			v.center.x *= s;
			v.center.y *= s;
			v.area.width *= s;
			v.area.height *= s;
		}
		inline void resolve(Frame& v, double s)
		{
			v.width.minimum *= s;
			v.width.maximum *= s;
			v.height.minimum *= s;
			v.height.maximum *= s;
		}
		inline void resolve(Guide& v, double s)
		{
			v.distance *= s;
		}
		inline void resolve(Table& v, double s)
		{
			v.style.horizontalSpacing *= s;
			v.style.verticalSpacing *= s;
		}
		inline void resolve(FlexibleSlot& v, double s)
		{
			v.minimum *= s;
			v.maximum *= s;
		}
		inline void resolve(Backdrop& v, double s)
		{
			v.radius *= s;
			resolve(v.inset, s);
		}
		inline void resolve(Border& v, double s)
		{
			v.width *= s;
			v.radius *= s;
		}
		inline void resolve(InnerShadow& v, double s)
		{
			v.blur *= s;
			v.spread *= s;
			v.radius *= s;
		}
		inline void resolve(Space& v, double s)
		{
			v.minimum *= s;
		}
		inline void resolve(Vector& v, double s)
		{
			v.path.scale(s);
			v.stroke *= s;
		}
		inline void resolve(Fill& v, double s)
		{
			v.radius *= s;
		}
		inline void resolve(Label& v, double s)
		{
			v.style.size *= s;
		}
		inline void resolve(Field& v, double s)
		{
			resolve(v.label, s);
			if (v.fit)
			{
				v.fit->minimum *= s;
				v.fit->maximum *= s;
				v.fit->extra *= s;
			}
		}
		inline void resolve(Picture& v, double s)
		{
			v.intrinsicScale = s;
		}
		inline void resolve(Mount& v, double s)
		{
			if (!v.custom || s == 1) return;
			auto value = v.transition();
			if (value.insertion.offset == Point{} && value.removal.offset == Point{}) return;
			value.insertion.offset.x *= s;
			value.insertion.offset.y *= s;
			value.removal.offset.x *= s;
			value.removal.offset.y *= s;
			v.set_transition(value);
		}

		// Flatten the typed expression in preorder at compile time. Bindings contain
		// the actual C++ values, so their destructors and alignment stay ordinary C++.
		template <class T, class... Children>
		struct Block
		{
			using Operation = T;
			using Structure = Block<T, typename Children::Structure...>;
			T data;
			std::tuple<Children...> children;
			static constexpr std::size_t count = 1 + (Children::count + ... + 0);
			static constexpr std::size_t landmark_count = (Children::landmark_count + ... + 0);

			static constexpr void compile(
				Instruction* code, std::uint32_t& cursor, std::uint16_t& labels, Landmark*& next)
			{
				auto i = cursor++;
				auto label = labels;
				if constexpr (std::is_same_v<T, Label> || std::is_same_v<T, Field>) ++labels;
				(Children::compile(code, cursor, labels, next), ...);
				std::uint8_t mask = uses<T>();
				for (auto j = i + 1; j < cursor; j = code[j].end) mask |= code[j].reads;
				code[i] = {cursor, label, kind<T>(), mask};
			}

			void compare(Block const& old, Delta& result, std::size_t& cursor) const
			{
				result.add(cursor++, changed(data, old.data));
				[&]<std::size_t... I>(std::index_sequence<I...>)
				{
					(std::get<I>(children).compare(std::get<I>(old.children), result, cursor), ...);
				}(std::index_sequence_for<Children...>{});
			}

			// Fold statically known uses with the dynamic operands while binding.
			// A fixed frame blocks incoming size, not changes inside the frame.
			ProposalInputs proposal_inputs(ProposalInputs child) const
			{
				if constexpr (std::is_same_v<T, Mount>) return {{}, {true, true}};
				if constexpr (std::is_same_v<T, Table>) return {{data.style.flexibleColumn.has_value(), false}};
				if constexpr (std::is_same_v<T, Fit>) return {{true, true}};
				if constexpr (std::is_same_v<T, Matrix> || std::is_same_v<T, Anchored> ||
							  std::is_same_v<T, Arrangement>)
					return {};
				if constexpr (std::is_same_v<T, Field> || std::is_same_v<T, Fill> || std::is_same_v<T, Vector>)
					return {{true, true}};
				if constexpr (std::is_same_v<T, Picture>)
				{
					bool flexible = data.sizing != Picture::Sizing::intrinsic;
					return {{flexible, flexible}};
				}
				if constexpr (std::is_same_v<T, Label>)
					return {{data.style.wrap || data.style.minimum_scale < 1 ||
								 data.style.truncation != TruncationMode::none,
						false}};
				if constexpr (std::is_same_v<T, Frame>)
					child.cut(data.width.minimum == data.width.maximum, data.height.minimum == data.height.maximum);
				if constexpr (std::is_same_v<T, Ideal>) child.cut(data.horizontal, data.vertical);
				if constexpr (std::is_same_v<T, Row> || std::is_same_v<T, Column>)
				{
					constexpr bool row = std::is_same_v<T, Row>;
					constexpr bool flexible = ((std::is_same_v<typename Children::Operation, Space> ||
												   std::is_same_v<typename Children::Operation, FlexibleSlot>) ||
											   ...);
					child.cut(row, !row);
					if (flexible) child.local.include({row, !row});
				}
				if constexpr (std::is_same_v<T, Lines>) return {{data.horizontal, !data.horizontal}};
				if constexpr (std::is_same_v<T, Viewport>)
				{
					using enum Viewport::Sizing;
					if (data.sizing != precomputed) return {{false, data.sizing == bounded || data.sizing == overflow}};
				}
				return child;
			}

			ProposalInputs bind(void const** values, std::size_t& cursor, double scale)
			{
				if constexpr (requires { resolve(data, scale); })
					if (scale != 1) resolve(data, scale);
				values[cursor++] = &data;
				ProposalInputs reads;
				std::apply([&](auto&... child) { (reads.include(child.bind(values, cursor, scale)), ...); }, children);
				return proposal_inputs(reads);
			}
		};

		// Inspection labels travel with the static program, not the hot instruction
		// stream. A label names an existing box and introduces no new operation.
		template <std::size_t N>
		struct LandmarkName
		{
			char text[N];
			consteval LandmarkName(char const (&name)[N])
			{
				static_assert(N > 1);
				std::copy_n(name, N, text);
			}
		};

		template <LandmarkName Name, class Root>
		struct Named : Root
		{
			using Structure = Named<Name, typename Root::Structure>;
			static constexpr std::size_t landmark_count = Root::landmark_count + 1;
			static constexpr void compile(
				Instruction* code, std::uint32_t& cursor, std::uint16_t& labels, Landmark*& next)
			{
				*next++ = {Name.text, std::uint16_t(cursor)};
				Root::compile(code, cursor, labels, next);
			}
		};

		template <class T>
		auto leaf(T value)
		{
			return Block<T>{std::move(value), {}};
		}

		// A constant is part of the structural type. It owns no per-mount
		// payload and is not visited by the typed value comparison.
		template <Fill Value>
		struct LiteralFill
		{
			static_assert(Value.radius == 0);
			using Operation = Fill;
			using Structure = Block<Fill>;
			static constexpr std::size_t count = 1, landmark_count = 0;
			ProposalInputs bind(void const** values, std::size_t& cursor, double) const
			{
				values[cursor++] = &Value;
				return {{true, true}};
			}
			void compare(LiteralFill const&, Delta&, std::size_t& cursor) const
			{
				++cursor;
			}
		};

		template <class T, class... Children>
		auto block(T data, std::tuple<Children...> children)
		{
			return Block<T, Children...>{std::move(data), std::move(children)};
		}

		// Literals change the binding layout, not the program. Share all
		// structural projections across palettes and dynamic equivalents.
		template <class Root>
		struct Compiled
		{
			struct Program
			{
				std::array<Instruction, Root::count> code;
				std::uint16_t labels;
				std::array<Landmark, Root::landmark_count> landmarks;
			};
			inline static constexpr auto program_ = [] consteval
			{
				static_assert(Root::count <= 65535, "split the component before generating more text slots");
				Program result{};
				std::uint32_t cursor = 0;
				auto next = result.landmarks.data();
				Root::compile(result.code.data(), cursor, result.labels, next);
				return result;
			}();
			inline static constexpr auto constraints_ = [] consteval
			{
				constexpr auto count = [] consteval
				{
					std::array<Constraint, 0> none{};
					return projection(program_.code, none);
				}();
				std::array<Constraint, count> result{};
				projection(program_.code, result);
				return result;
			}();

			inline static constexpr auto motion_ = [] consteval
			{
				constexpr auto active = [](Instruction i)
				{
					return i.opcode == kind<Mount>() || i.opcode == kind<Offset>() || i.opcode == kind<Opacity>();
				};
				constexpr auto count = std::ranges::count_if(program_.code, active);
				std::array<std::uint16_t, count> result{};
				std::size_t cursor{};
				for (std::size_t i = 0; i < program_.code.size(); ++i)
					if (active(program_.code[i])) result[cursor++] = std::uint16_t(i);
				return result;
			}();
			inline static constexpr auto paint_steps_ = [] consteval
			{
				constexpr auto count = paint_projection(program_.code, {});
				std::array<PaintStep, count> result{};
				paint_projection(program_.code, result);
				return result;
			}();
			inline static constexpr PaintPlan paint = paint_plan(program_.code, paint_steps_);
		};

		template <class Root>
		class Bindings final : public Body
		{
			using Plan = Compiled<typename Root::Structure>;
			static Delta compare(Body const& a, Body const& b)
			{
				Delta result;
				std::size_t cursor{};
				static_cast<Bindings const&>(a).owned_.compare(static_cast<Bindings const&>(b).owned_, result, cursor);
				return result;
			}
			inline static constexpr Schema schema{compare, Plan::program_.landmarks, Plan::motion_, Plan::paint};
			[[no_unique_address]] Root owned_;
			std::array<void const*, Root::count> addresses_;

		public:
			explicit Bindings(Root root, double scale = 1) : Body(schema), owned_(std::move(root))
			{
				std::size_t cursor = 0;
				inputs = owned_.bind(addresses_.data(), cursor, scale);
				code = Plan::program_.code;
				constraints = Plan::constraints_;
				label_count = Plan::program_.labels;
				values = addresses_;
			}
			Bindings(Bindings const&) = delete;
		};

		struct Region;
		using Snapshot = std::shared_ptr<Region const>;

		// Flattening structural collections must not merge the same local row ID
		// under two parents. Ordinary sites and single-level lists allocate no path.
		struct Address
		{
			using Path = std::vector<std::uint64_t>;
			std::size_t site;
			std::uint64_t key;
			std::shared_ptr<Path const> parents{};

			bool operator==(Address const& other) const
			{
				return site == other.site && key == other.key &&
				       (parents == other.parents || (parents && other.parents && *parents == *other.parents));
			}
			std::size_t hash() const noexcept
			{
				constexpr auto factor = 0x9e3779b97f4a7c15ULL;
				auto result = site * factor ^ key;
				if (parents)
					for (auto parent : *parents) result = result * factor ^ parent;
				return result;
			}
		};

		// A remounted conditional starts a new interaction lifetime but can still
		// reverse a visual exit for its previous structural site and logical key.
		struct VisualKey
		{
			Address address;
			void const* type;
			bool operator==(VisualKey const&) const = default;
		};

		struct Region
		{
			std::uint64_t identity;
			VisualKey key;
			std::shared_ptr<Body const> body;
			std::vector<Snapshot> children;
			std::shared_ptr<Animation const> motion;
			bool has_motion{};
			bool sampled_layout{};
			Axes reads{};
			std::uint8_t changed_products{};
			std::uint64_t revision{1};
			std::uint64_t changed_sites{};

			void bind(std::shared_ptr<Body const> next, Snapshot const& previous)
			{
				body = std::move(next);
				if (!previous) return;
				auto delta = body->difference(*previous->body);
				revision = previous->revision;
				if (delta.mask)
				{
					++revision;
					changed_products = delta.mask;
					changed_sites = delta.sites;
				}
				else
				{
					// The version belongs to the operands, not to updates of children.
					body = previous->body;
					changed_products = previous->changed_products;
					changed_sites = previous->changed_sites;
				}
			}

			// A worker may be several evaluations behind. Do not keep the
			// previous tree alive, or apply a delta to an unaccepted frame.
			Delta difference(Region const& old) const
			{
				if (body == old.body) return {};
				if (identity == old.identity && revision > 1 && revision == old.revision + 1)
					return {changed_sites, changed_products};
				return body->difference(*old.body);
			}
		};

		struct Dimensions
		{
			Snapshot program;
			Proposal proposal;
			Fonts fonts;
			Size size;
			std::shared_ptr<Metrics const> metrics;
		};

		struct Prerequisite : Dimensions
		{
			std::vector<Measured> children;
		};
	} // namespace ir

	namespace detail
	{
		std::vector<bool> proposals(ir::Body const&, Proposal, std::span<Proposal>);
		bool same_geometry(ir::Snapshot const&, ir::Snapshot const&);
		inline void reuse_offers(ir::Snapshot const& tree, Proposal proposal, Fonts const& fonts, auto const& prior,
			std::span<Proposal> slots, std::vector<bool>& deferred)
		{
			if (deferred.empty() || !prior || prior->children.size() != slots.size() || prior->fonts != fonts ||
				prior->proposal != proposal || !same_geometry(tree, prior->program))
				return;
			for (std::size_t i = 0; i < slots.size(); ++i)
				if (deferred[i]) slots[i] = prior->children[i]->proposal;
			deferred.clear();
		}
		using ResolveMount = std::function<Status(std::size_t, Proposal)>;
		using ChildDimensions = std::function<ir::Dimensions const&(std::size_t)>;
		inline bool same_measurement(ir::Dimensions const& a, ir::Dimensions const& b)
		{
			// A new or removed reader changes the projection, not the child's geometry.
			if (a.size != b.size) return false;
			return !a.proposal.baselines || !b.proposal.baselines || a.metrics->baselines == b.metrics->baselines;
		}
		void reuse_measurement(ir::Dimensions&, ir::Dimensions const&, ChildDimensions const&);
		Status measure_node(
			ir::Dimensions&, ir::Dimensions const*, ChildDimensions const&, ResolveMount const& resolve = {});
		Result<ir::Measured> measure_prefix(ir::Snapshot, Proposal, Fonts, ir::Measured prior);
	} // namespace detail
} // namespace retinue::ui
