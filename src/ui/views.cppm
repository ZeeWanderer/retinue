module;

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

export module retinue.ui;
export import retinue.ui.dialect;
export import :observation;
export import :program;
export import :scroll;
export import :composition;
export import :canvas;
export import :edit;

namespace retinue::ui::detail
{

	template <class T>
	concept Content = std::derived_from<T, Modifiers>;

	auto leaf(auto value)
	{
		return Expression{[value = std::move(value)](Builder&) mutable { return ir::leaf(std::move(value)); }};
	}

	struct ShapeOperand
	{
		ir::Fill value;
		auto operator()(Builder&) const
		{
			return ir::leaf(value);
		}
	};

	template <class Style, Content... Children>
	auto stack(Style style, Children... children)
	{
		return Expression{[style, ... children = std::move(children)](Builder& out) mutable
			{
				// List-initialization also fixes the order of component site allocation.
				return ir::block(style, std::tuple{std::move(children).bind(out)...});
			}};
	}

} // namespace retinue::ui::detail

export namespace retinue::ui
{

	class Text : public detail::Modifiers
	{
		ir::Label label_;
		bool explicit_font_{}, explicit_color_{};
		bool explicit_scale_{}, explicit_truncation_{}, explicit_wrap_{}, explicit_alignment_{};

	public:
		explicit Text(std::string text) : label_{std::move(text), {}} {}
		template <class... Args>
		static Text formatted(std::format_string<Args...> format, Args&&... args)
		{
			return Text(std::format(format, std::forward<Args>(args)...));
		}
		Text appending(std::string_view suffix) &&
		{
			label_.text.append(suffix);
			return std::move(*this);
		}
		Text appending(std::string_view suffix, Color color) &&
		{
			auto begin = label_.text.size();
			label_.text.append(suffix);
			label_.style.color.append(begin, label_.text.size(), color);
			return std::move(*this);
		}
		Text font(double size) &&
		{
			return std::move(*this).font(Font{size});
		}
		Text font(Font font) &&
		{
			explicit_font_ = true;
			label_.style.size = font.size;
			label_.style.family = font.family;
			return std::move(*this);
		}
		Text foregroundStyle(Color color) &&
		{
			explicit_color_ = true;
			label_.style.color.argb = color.argb;
			return std::move(*this);
		}
		Text minimumScaleFactor(double factor) &&
		{
			explicit_scale_ = true;
			label_.style.minimum_scale = std::clamp(factor, 0., 1.);
			return std::move(*this);
		}
		Text truncationMode(TruncationMode mode) &&
		{
			explicit_truncation_ = true;
			label_.style.truncation = mode;
			return std::move(*this);
		}
		Text multiline(bool wrap = true) &&
		{
			explicit_wrap_ = true;
			label_.style.wrap = wrap;
			return std::move(*this);
		}
		Text multilineTextAlignment(HorizontalAlignment alignment) &&
		{
			explicit_alignment_ = true;
			label_.style.alignment = alignment;
			return std::move(*this);
		}
		auto bind(detail::Builder&) &&
		{
			if (!explicit_font_)
			{
				auto font = inherited<detail::FontDefaults>();
				label_.style.size = font.size;
				label_.style.family = font.family;
			}
			if (!explicit_color_) label_.style.color.argb = inherited<detail::InkDefaults>().argb;
			if (!explicit_scale_) label_.style.minimum_scale = inherited<detail::MinimumScaleDefaults>();
			if (!explicit_truncation_) label_.style.truncation = inherited<detail::TruncationDefaults>();
			if (!explicit_wrap_) label_.style.wrap = inherited<detail::MultilineDefaults>();
			if (!explicit_alignment_) label_.style.alignment = inherited<detail::TextAlignmentDefaults>();
			return ir::leaf(std::move(label_));
		}
		void keyed(detail::Builder& b, std::size_t site, std::uint64_t key) &&
		{
			b.mount<detail::Inline>({site, key}, std::tuple{std::move(*this)});
		}
	};

	template <class Perform>
		requires(std::invocable<Perform&> || std::invocable<Perform&, Rect>)
	auto Button([[clang::annotate("retinue", dialect::Role::retained)]] Perform perform)
	{
		return [fn = std::move(perform)]<detail::Content Label>(Label label) mutable
		{
			using Style = std::conditional_t<std::same_as<Label, Text>, detail::InheritedButton, std::monostate>;
			return detail::Interactive<Label, Style>{{}, std::move(label), Role::button,
				{.activate = [action = std::move(fn)](Rect bounds) mutable
					{
						if constexpr (std::invocable<Perform&>) action();
						else action(bounds);
					}}};
		};
	}

	inline auto Button(std::string title, [[clang::annotate("retinue", dialect::Role::retained)]] auto perform)
	{
		return Button(std::move(perform))(Text(std::move(title)));
	}

	struct Toggle : detail::Modifiers
	{
		std::string title;
		ReadOnly<bool> value;
		std::function<void()> change;

		Toggle(std::string title, Binding<bool> state)
			: title(std::move(title)), value(state.project()), change([state] { state.set(!state()); })
		{
		}

		// For settings committed by an owner, the indication must reflect the
		// observed result, never the fact that a change was requested.
		Toggle(std::string title, ReadOnly<bool> state,
			[[clang::annotate("retinue", dialect::Role::retained)]] std::invocable auto action)
			: title(std::move(title)), value(std::move(state)), change(std::move(action))
		{
		}

		auto toggleStyle(auto style) &&
		{
			struct Adapter
			{
				ReadOnly<bool> value;
				decltype(style) appearance;
				auto body(Text label, ButtonState state) const
				{
					return appearance.body(std::move(label), value(), state);
				}
			};
			return Button(std::move(title), std::move(change)).buttonStyle(Adapter{value, std::move(style)});
		}

		auto bind(detail::Builder& out) &&
		{
			auto first = out.cursor();
			std::move(*this).keyed(out, out.site(), 0);
			return ir::leaf(ir::Mount{first});
		}
		void keyed(detail::Builder& out, std::size_t site, std::uint64_t key) &&
		{
			auto const& style = inherited<detail::ControlDefaults<detail::ControlKind::toggle>>();
			if (!style) title += value() ? ": on" : ": off";
			auto button = Button(std::move(title), std::move(change));
			detail::Interactive<Text> control{{}, std::move(button.label), button.role, std::move(button.callbacks)};
			if (style) (*style)(out, site, key, std::move(control), [source = value] { return source(); });
			else std::move(control).keyed(out, site, key);
		}
	};

	namespace detail
	{
		struct FieldContent
		{
			auto operator()(TextInput model, Typeface font) const
			{
				return Expression{[model, font](Builder& out)
					{
						auto action = out.listen(EditorBinding{model, inherited<SubmitKey>()});
						auto& defaults = inherited<FieldDefaults>();
						auto field = model.display(action, font, defaults.selection);
						if (!model.multiline()) field.fit = defaults.fit;
						return ir::leaf(std::move(field));
					}};
			}

			auto operator()(TextInput model, Typeface font, Text prompt, Alignment alignment) const
			{
				// Only the background comes and goes. The editor owns measurement, hits and the caret.
				auto hint = Expression{[model, prompt = std::move(prompt)](Builder& out) mutable
					{
						auto first = out.cursor();
						if (!model.multiline() && model.text().empty() && !model.composing())
							std::move(prompt).keyed(out, out.site(), 0);
						return ir::leaf(ir::Mount{first, out.cursor() - first});
					}};
				return (*this)(model, font).background(alignment)(std::move(hint)).clipped();
			}
		};

		template <TextMode mode, class T>
		auto editor(Binding<T> text, Typeface style)
		{
			static constexpr auto field = factory(
				[](Binding<T> value, Typeface font, auto... prompt)
				{
					auto edit = state<"editor">([] { return TextInput{mode}; });
					edit().sync(value);
					auto content = factory(FieldContent{})(edit(), font, std::move(prompt)...);
					if constexpr (FieldNumber<T>)
						return std::move(content).onSubmit(
							[input = edit(), action = inherited<SubmitKey>()]
							{
								if (input.submit() && action) (*action)();
							});
					else return content;
				});
			return field(std::move(text), style);
		}

		template <class F, class Input>
		struct PromptableField : Invocation<F, Input, Typeface>
		{
			auto prompt(Text label, Alignment alignment = Alignment::leading) &&
			{
				auto& [input, font] = this->inputs;
				return factory(F{})(std::move(input), font, std::move(label), alignment);
			}
		};
	} // namespace detail

	inline auto TextField(TextInput edit, Typeface style = {})
	{
		return detail::PromptableField{detail::factory(detail::FieldContent{})(std::move(edit), style)};
	}

	inline auto TextField(Binding<std::string> text, Typeface style = {})
	{
		return detail::PromptableField{detail::editor<TextMode::line>(std::move(text), style)};
	}

	template <detail::FieldNumber T>
	auto TextField(Binding<T> value, Typeface style = {})
	{
		return detail::PromptableField{detail::editor<TextMode::line>(std::move(value), style)};
	}

	inline auto SecureField(Binding<std::string> text, Typeface style = {})
	{
		return detail::editor<TextMode::secure>(std::move(text), style);
	}

	inline auto TextEditor(Binding<std::string> text, Typeface style = {})
	{
		return detail::editor<TextMode::paragraph>(std::move(text), style);
	}

	struct TimelineContext
	{
		Time now;
		std::optional<Time> next;
	};

	// For labels with variable precision, schedule the next visible change.
	// Leaving next unset retires this clock without removing the view.
	template <class Body>
	auto TimelineView([[clang::annotate("retinue", dialect::Role::retained)]] Body body)
	{
		static constexpr auto clock = detail::factory(
			[](Body content)
			{
				return detail::Expression{[content = std::move(content)](detail::Builder& out)
					{
						TimelineContext tick{out.now(), {}};
						auto view = std::invoke(content, tick);
						out.schedule(tick.next);
						return std::move(view).bind(out);
					}};
			});
		return clock(std::move(body));
	}

	template <class Body>
	auto TimelineView(
		std::chrono::milliseconds interval, [[clang::annotate("retinue", dialect::Role::retained)]] Body body)
	{
		static constexpr auto clock = detail::factory(
			[](std::chrono::milliseconds period, Body content)
			{
				return detail::Expression{[period, content = std::move(content)](detail::Builder& out)
					{ return std::invoke(content, out.timeline(period)).bind(out); }};
			});
		return clock(interval, std::move(body));
	}

	// Decorative timelines keep their first frame under reduced motion.
	// Ordinary interval and deadline timelines always follow their clocks.
	struct AnimationSchedule
	{
		std::chrono::milliseconds interval;
		std::chrono::milliseconds delay{};
	};

	template <class Body>
	auto TimelineView(AnimationSchedule schedule, [[clang::annotate("retinue", dialect::Role::retained)]] Body body)
	{
		static constexpr auto clock = detail::factory(
			[](AnimationSchedule timing, Body content)
			{
				return detail::Expression{[timing, content = std::move(content)](detail::Builder& out)
					{
						std::chrono::duration<double> elapsed{};
						if (reducedMotion()) out.schedule({});
						else elapsed = out.timeline(timing.interval, timing.delay);
						return std::invoke(content, elapsed).bind(out);
					}};
			});
		return clock(schedule, std::move(body));
	}

	// A single, non-interactive overlay outside the scrollers shares their
	// accepted clips. Its placement is in the overlay's logical units.
	template <class Body>
	auto HelpOverlay(std::chrono::milliseconds delay, [[clang::annotate("retinue", dialect::Role::retained)]] Body body)
	{
		static constexpr auto layer = detail::factory(
			[](std::chrono::milliseconds interval, Body content)
			{
				return detail::Expression{[interval, content = std::move(content)](detail::Builder& out)
					{
						auto first = out.cursor();
						auto& help = out.help();
						std::optional<Time> wake;
						if (help)
						{
							auto due = help->entered + interval;
							if (due > out.now()) wake = due;
							else
							{
								auto r = help->anchor.visible;
								auto s = out.scale;
								Rect bounds{r.x / s, r.y / s, r.width / s, r.height / s};
								std::invoke(content, help->text, bounds)
									.allowsHitTesting(false)
									.keyed(out, out.site(), 0);
							}
						}
						out.schedule(wake);
						return ir::leaf(ir::Mount{first, out.cursor() - first});
					}};
			});
		return layer(delay, std::move(body));
	}

	struct Path
	{
		paint::Path path;
		auto fill(this auto self, Color color)
		{
			return detail::leaf(ir::Vector{std::move(self.path), color});
		}
		auto stroke(this auto self, Color color, double width = 1)
		{
			return detail::leaf(ir::Vector{std::move(self.path), width == 0 ? Color{} : color, width});
		}
	};

	struct Rectangle
	{
		constexpr auto fill(Color color) const
		{
			return detail::Expression{detail::ShapeOperand{{color, 0}}};
		}
	};

	struct Circle
	{
		constexpr auto fill(Color color) const
		{
			return detail::Expression{detail::ShapeOperand{{color, 0, true}}};
		}
	};

	struct RoundedRectangle
	{
		double cornerRadius;
		constexpr auto fill(Color color) const
		{
			return detail::Expression{detail::ShapeOperand{{color, cornerRadius}}};
		}
	};

	class Image : public detail::Modifiers
	{
		ir::Picture picture_;
		ImageResource resource_;

		ir::Picture resolve(detail::Builder& out) &&
		{
			if (resource_)
			{
				auto size = picture_.sizing == ir::Picture::Sizing::intrinsic ? Size{} : out.imageProposal;
				if (auto pixels = out.pixels(resource_, size, picture_.interpolation)) picture_.image.emplace(*pixels);
			}
			return std::move(picture_);
		}

	public:
		enum class RenderingMode
		{
			original,
			templateImage
		};

		explicit Image(paint::Asset image) : picture_{std::move(image)} {}
		explicit Image(ImageResource source) : resource_(std::move(source)) {}
		explicit Image(std::shared_ptr<paint::Image const> const& source)
		{
			if (source) picture_.image.emplace(*source);
		}
		/// Draw this asset in the same slot until the source supplies pixels.
		Image placeholder(paint::Asset fallback) &&
		{
			if (!picture_.image) picture_.image.emplace(std::move(fallback));
			return std::move(*this);
		}
		/// Stretch to the size proposed by the parent, including while loading.
		Image resizable() &&
		{
			picture_.sizing = ir::Picture::Sizing::stretch;
			return std::move(*this);
		}
		/// Accept the proposal and center the largest image that preserves aspect ratio.
		Image scaledToFit() &&
		{
			picture_.sizing = ir::Picture::Sizing::fit;
			return std::move(*this);
		}
		/// Select linear filtering or nearest pixels. Vectors always draw from geometry.
		Image interpolation(Interpolation mode) &&
		{
			picture_.interpolation = mode;
			return std::move(*this);
		}
		/// A template uses the image's alpha and either the supplied tint or the current foreground.
		auto renderingMode(RenderingMode mode, std::optional<Color> tint = {}) &&
		{
			return detail::Expression{[source = std::move(*this), mode, tint](detail::Builder& out) mutable
				{
					// Resolve before the mask creates a new region so the outer frame selects the rendition.
					auto picture = std::move(source).resolve(out);
					if (mode == RenderingMode::original)
						return detail::factory(detail::Inline{})(detail::leaf(std::move(picture))).bind(out);

					// A mask takes its size from the fill, not from the image.
					FrameOptions slot;
					if (picture.sizing == ir::Picture::Sizing::intrinsic)
					{
						slot.width = picture.image ? picture.image->width() : 0;
						slot.height = picture.image ? picture.image->height() : 0;
					}
					auto color = tint ? *tint : inherited<detail::InkDefaults>();
					return Rectangle{}.fill(color).frame(slot).mask()(detail::leaf(std::move(picture))).bind(out);
				}};
		}
		auto bind(detail::Builder& out) &&
		{
			return ir::leaf(std::move(*this).resolve(out));
		}
		void keyed(detail::Builder& b, std::size_t site, std::uint64_t key) &&
		{
			b.mount<detail::Inline>({site, key}, std::tuple{std::move(*this)});
		}
	};

	inline auto Spacer(double minimum = 0)
	{
		return detail::leaf(ir::Space{minimum});
	}

	namespace detail
	{
		template <class Style>
		struct Container
		{
			Style style;
			template <Content... Children>
			auto operator()(Children... children) &&
			{
				return stack(style, std::move(children)...);
			}
		};
	} // namespace detail

	inline auto HStack(Stack<VerticalAlignment> style = {})
	{
		return detail::Container{ir::Row{style}};
	}
	inline auto VStack(Stack<HorizontalAlignment> style = {})
	{
		return detail::Container{ir::Column{style}};
	}
	inline auto ZStack(Alignment alignment = {})
	{
		return detail::Container{ir::Layers{alignment}};
	}

	// A fitting layout has a statically bounded set of prerequisite slots
	// followed by one builder that needs the resulting proposal (e.g. a grid).
	template <std::size_t N>
	struct Allocation
	{
		Size size;
		std::array<Point, N> origins;
		Rect content;
	};

	template <class Policy, class Make, detail::Content... Sibling>
		requires(sizeof...(Sibling) > 0 && std::invocable<Make const&, Size>)
	auto FittingLayout(
		Policy policy, [[clang::annotate("retinue", dialect::Role::retained)]] Make make, Sibling... siblings)
	{
		using Builder = detail::Builder;
		using Factory = std::shared_ptr<Make const>;
		static constexpr auto content = detail::factory([](Factory const& f, Size size) { return (*f)(size); });
		static constexpr auto layout = detail::factory(
			[](Policy const& policy, Factory const& f, Sibling const&... children)
			{
				return detail::Expression{[&](Builder& out)
					{
						constexpr auto count = sizeof...(Sibling);
						std::array<Size, count> sizes{};
						ir::Arrangement plan;
						plan.measured.resize(count);
						auto mount = [&](auto child)
						{
							std::move(child).keyed(out, out.site(), 0);
						};
						(mount(children), ...);
						auto measure = [&](std::size_t index, Proposal proposal)
						{
							auto& measured = plan.measured[index];
							measured = out.measure(index, proposal);
							if (measured)
								sizes[index] = {measured->size.width / out.scale, measured->size.height / out.scale};
						};
						// Later proposals may depend on earlier sizes. Keep mount identity
						// and traversal independent of this single measurement pass.
						if constexpr (requires { Policy::measurementOrder; })
						{
							static_assert(
								[]
								{
									std::array<bool, count> seen{};
									for (auto index : Policy::measurementOrder)
									{
										if (index >= count || seen[index]) return false;
										seen[index] = true;
									}
									return std::ranges::all_of(seen, std::identity{});
								}());
							for (auto index : Policy::measurementOrder)
								measure(index, policy.proposal(index, std::as_const(sizes)));
						}
						else
							for (std::size_t i = 0; i < count; ++i) measure(i, policy.proposal(i));
						Allocation<count> result = policy.place(sizes);
						auto box = result.content;
						auto valid = [](double value)
						{
							return std::isfinite(value) && value >= 0;
						};
						if (!valid(box.width) || !valid(box.height) || !valid(result.size.width) ||
							!valid(result.size.height))
							out.reject({Errc::invalid, "layout allocation"});
						plan.size = {result.size.width * out.scale, result.size.height * out.scale};
						plan.remainder = {box.width * out.scale, box.height * out.scale};
						auto place = [&](Point p)
						{
							if (!std::isfinite(p.x) || !std::isfinite(p.y))
								out.reject({Errc::invalid, "layout origin"});
							plan.origins.push_back({p.x * out.scale, p.y * out.scale});
						};
						plan.origins.reserve(count + 1);
						for (auto origin : result.origins) place(origin);
						place({box.x, box.y});
						content(f, Size{box.width, box.height}).keyed(out, out.site(), 0);
						// Read order can differ from measurement order. For example a search
						// field belongs between its leading and trailing fixed controls.
						return [&]<std::size_t... I>(std::index_sequence<I...>)
						{
							constexpr auto slot = Policy::contentIndex;
							static_assert(slot <= count);
							return ir::block(std::move(plan), std::tuple{ir::leaf(ir::Mount{I < slot  ? I :
																							I == slot ? count :
																										I - 1})...});
						}(std::make_index_sequence<count + 1>{});
					}};
			});
		return layout(std::move(policy), std::make_shared<Make const>(std::move(make)), std::move(siblings)...);
	}

	namespace detail
	{
		template <class Policy, class... Sibling>
		struct MeasuredSlots
		{
			Policy policy;
			std::tuple<Sibling...> slots;

			template <class Make>
			auto content([[clang::annotate("retinue", dialect::Role::retained)]] Make make) &&
			{
				return std::apply([&](auto&&... child)
					{ return FittingLayout(std::move(policy), std::move(make), std::move(child)...); },
					std::move(slots));
			}
		};
	} // namespace detail

	// Keep the measured children in source order. Only the content factory
	// escapes to run when the layout has an actual proposal.
	template <class Policy>
	auto FittingLayout(Policy policy)
	{
		return [policy = std::move(policy)]<detail::Content... Sibling>(Sibling... child) mutable
		{
			return detail::MeasuredSlots<Policy, Sibling...>{std::move(policy), {std::move(child)...}};
		};
	}

	struct RemainingColumn
	{
		Size size;
		double spacing{};
		static constexpr std::size_t contentIndex = 1;
		Proposal proposal(std::size_t) const
		{
			return {size.width, {}};
		}
		Allocation<1> place(std::array<Size, 1> measured) const
		{
			auto header = measured[0];
			auto top = header.height + spacing;
			return {size, {Point{(size.width - header.width) * .5, 0}},
				{0, top, size.width, std::max(0., size.height - top)}};
		}
	};

	struct AdaptiveRow
	{
		double width;
		Size minimum;
		double spacing{}, lineSpacing{};
		static constexpr std::size_t contentIndex = 1;
		Proposal proposal(std::size_t) const
		{
			return {};
		}
		Allocation<2> place(std::array<Size, 2> measured) const
		{
			auto [leading, trailing] = measured;
			auto right = width - trailing.width;
			auto end = right - spacing;
			auto start = leading.width + spacing;
			auto wrap = end - start < minimum.width;
			auto height = std::max(minimum.height, trailing.height);
			auto row = wrap ? leading.height + lineSpacing : 0.;
			if (!wrap) height = std::max(height, leading.height);
			auto x = wrap ? 0. : start;
			return {{width, row + height},
				{Point{0, wrap ? 0. : (height - leading.height) * .5},
					Point{right, row + (height - trailing.height) * .5}},
				{x, row + (height - minimum.height) * .5, std::max(0., end - x), minimum.height}};
		}
	};

	struct StepperStyle
	{
		Color foreground{0xffffffff};
		Color background{0x18000000}, hover{0x30ffffff}, pressed{0x50ffffff};
		auto body(auto label, ButtonState state) const
		{
			return std::move(label)
			    .background(state.isPressed ? pressed :
							state.isHovered ? hover :
											  background,
					{.cornerRadius = 3})
			    .border(foreground, {.width = state.isKeyboardFocused ? 1. : 0., .cornerRadius = 3});
		}
	};

	inline auto Stepper(Binding<std::string> value, IntegerSteps steps, StepperStyle style = {})
	{
		auto arrow = [&](bool up)
		{
			paint::Path path;
			auto end = up ? 5. : 1.;
			path.move(1, end).line(5, 6 - end).line(9, end);
			return Button([value, steps, up] { steps.apply(value, up); })(Path{std::move(path)}
																			  .stroke(style.foreground, 1.5)
																			  .frame({.width = 10, .height = 6})
																			  .frame({.width = 22, .height = 15}))
			    .buttonStyle(style)
			    .help(up ? "Increase" : "Decrease");
		};
		return VStack()(arrow(true), arrow(false));
	}

	// Logical windows share one host surface. Each window gets a local coordinate
	// system; stacking and hit priority follow declaration order.
	struct WindowGeometry
	{
		Rect screen;
		Rect available;
		std::optional<PanelPosition> position;
		bool operator==(WindowGeometry const&) const = default;

		DragGesture dragGesture() const
		{
			return position ? position->dragGesture() : DragGesture{};
		}
	};

	struct WindowPlacement
	{
		Size minimumSize;
		Alignment alignment = Alignment::topLeading;
		EdgeInsets insets{};
		bool operator==(WindowPlacement const&) const = default;
	};

	namespace detail
	{
		struct WindowKey
		{
			static constexpr WindowGeometry initial{};
		};
	} // namespace detail

	inline WindowGeometry const& currentWindow()
	{
		return inherited<detail::WindowKey>();
	}

	inline auto WindowGroup(Size size)
	{
		return [size]<detail::Content... Content>(Content... content)
		{
			Rect screen{0, 0, size.width, size.height};
			return ZStack(Alignment::topLeading)(std::move(content)...)
			    .frame({.width = size.width, .height = size.height, .alignment = Alignment::topLeading})
			    .clipped()
			    .template environment<detail::WindowKey>({screen, screen, {}});
		};
	}

	inline auto Window(PanelPosition position, WindowPlacement placement)
	{
		return [position, placement]<detail::Content... Content>(Content... content)
		{
			static constexpr auto window = detail::factory(
				[](PanelPosition position, WindowPlacement placement, auto body)
				{
					auto screen = currentWindow().screen;
					auto [size, alignment, insets] = placement;
					auto [top, right, bottom, left] = insets;
					auto width = screen.width - size.width - left - right;
					auto height = screen.height - size.height - top - bottom;
					auto p = position.resolve(screen, size,
						{screen.x + left + width * alignmentFraction(alignment.horizontal),
							screen.y + top + height * alignmentFraction(alignment.vertical)});
					Rect available{p.x, p.y, screen.right() - p.x, screen.bottom() - p.y};
					return std::move(body)
					    .template environment<detail::WindowKey>({screen, available, position})
					    .offset(p);
				});
			return window(position, placement, ZStack(Alignment::topLeading)(std::move(content)...));
		};
	}

	enum class AnchorSpace
	{
		window,
		screen
	};

	inline auto Popover(PopoverPlacement attachment, Size preferred, AnchorSpace space = AnchorSpace::window)
	{
		return [attachment, preferred, space]<detail::Content... Content>(Content... content)
		{
			static constexpr auto popup = detail::factory(
				[](PopoverPlacement placement, Size size, AnchorSpace space, auto body)
				{
					auto& parent = currentWindow();
					Point origin{parent.available.x, parent.available.y};
					if (space == AnchorSpace::window) placement.anchor = placement.anchor.offset(origin);
					auto r = placement.resolve(parent.screen, size);
					return std::move(body)
					    .template environment<detail::WindowKey>({parent.screen, r, {}})
					    .offset({r.x - origin.x, r.y - origin.y});
				});
			return popup(attachment, preferred, space, ZStack(Alignment::topLeading)(std::move(content)...));
		};
	}
	inline auto HFlow(Flow<VerticalAlignment> style = {})
	{
		return detail::Container{ir::Lines{style.spacing, style.lineSpacing, true, alignmentFraction(style.alignment)}};
	}
	inline auto VFlow(Flow<HorizontalAlignment> style = {})
	{
		return detail::Container{
			ir::Lines{style.spacing, style.lineSpacing, false, alignmentFraction(style.alignment)}};
	}

	namespace detail
	{

		// A result block is a list of siblings, not an implicit vertical stack.
		// Reserve both alternatives' site ranges even when only one is evaluated.
		// The other half of the address remains the full caller-supplied collection key.
		template <class C>
		constexpr std::size_t slots()
		{
			if constexpr (requires { C::structural_slots; }) return C::structural_slots;
			else return 1;
		}

		template <class Child>
		void emit(
			Builder& out, std::size_t site, std::optional<std::uint64_t> key, Child&& child, auto const& transform)
		{
			if constexpr (requires { std::forward<Child>(child).expand(out, site, key, transform); })
				std::forward<Child>(child).expand(out, site, key, transform);
			else transform(std::forward<Child>(child)).keyed(out, site, key.value_or(0));
		}

		struct Span : Modifiers
		{
			auto bind(this auto self, Builder& out)
			{
				auto first = out.cursor();
				std::move(self).expand(out, out.site(slots<decltype(self)>()), std::nullopt, std::identity{});
				return ir::leaf(ir::Mount{first, out.cursor() - first});
			}
			void keyed(this auto self, Builder& out, std::size_t site, std::uint64_t key)
			{
				out.mount<Inline>({site, key}, std::tuple{std::move(self)});
			}
		};

		template <class... C>
		struct Siblings : Span
		{
			std::tuple<C...> content;
			static constexpr auto structural_slots = (slots<C>() + ... + 0);
			void expand(Builder& out, std::size_t site, std::optional<std::uint64_t> key, auto const& transform) &&
			{
				std::apply([&](auto&... child)
					{ ((emit(out, site, key, std::move(child), transform), site += slots<C>()), ...); }, content);
			}
		};

		template <class... Cases>
		struct Choice : Span
		{
			// Two cases can produce the same type. The case ordinal, not the
			// type or the selected value, determines the child's site.
			std::variant<std::monostate, Cases...> content;
			static constexpr auto structural_slots = (slots<Cases>() + ... + 0);
			void expand(Builder& out, std::size_t site, std::optional<std::uint64_t> key, auto const& transform) &&
			{
				[&]<std::size_t... I>(std::index_sequence<I...>)
				{
					((content.index() == I + 1 ? emit(out, site, key, std::move(std::get<I + 1>(content)), transform) :
												 void(),
						 site += slots<Cases>()),
						...);
				}(std::index_sequence_for<Cases...>{});
			}
		};

		template <class Child>
		struct Repeated : Span
		{
			static constexpr auto structural_slots = slots<Child>();
			std::vector<std::pair<std::uint64_t, Child>> children;

			void expand(Builder& out, std::size_t site, std::optional<std::uint64_t> parent, auto const& transform) &&
			{
				out.withinRow(parent,
					[&]
					{
						std::unordered_set<std::uint64_t> keys;
						for (auto& [id, child] : children)
						{
							if (!keys.insert(id).second)
							{
								out.reject({Errc::invalid, "duplicate collection key"});
								break;
							}
							emit(out, site, id, std::move(child), transform);
						}
					});
			}
		};

		struct PlainPicker
		{
			auto body(auto label, bool selected, ButtonState) const
			{
				return std::move(label).opacity(selected ? 1. : .65);
			}
		};

		template <class Value, class Style>
		struct OptionStyle
		{
			ReadOnly<Value> selection;
			Value tag;
			Style style;
			bool selected() const
			{
				return selection() == tag;
			}
			static constexpr bool inheritedPicker = std::same_as<Style, PlainPicker>;
			auto body(auto label, ButtonState state) const
			{
				return style.body(std::move(label), selected(), state);
			}
		};

		// Traverse the existing builder once. A tag is a selection value, not a
		// replacement for the structural site or the collection's identity.
		template <class Value, class Change, class Options, class Style = PlainPicker>
		struct OptionsView : Span
		{
			static constexpr auto structural_slots = slots<Options>();
			ReadOnly<Value> selection;
			Change change;
			Options options;
			Style style;

			auto pickerStyle(auto next) &&
			{
				return OptionsView<Value, Change, Options, decltype(next)>{
					{}, selection, std::move(change), std::move(options), std::move(next)};
			}

			void expand(Builder& out, std::size_t site, std::optional<std::uint64_t> key, auto const& transform) &&
			{
				std::move(options).expand(out, site, key,
					[&]<class Label>(Tagged<Label, Value> option)
					{
						auto action = [set = change, tag = option.value]() mutable
						{
							std::invoke(set, tag);
						};
						return transform(Button(std::move(action))(std::move(option.label))
								.buttonStyle(OptionStyle<Value, Style>{selection, std::move(option.value), style}));
					});
			}
		};
	} // namespace detail

	template <std::equality_comparable Value, std::invocable<Value> Change>
	auto Picker(ReadOnly<Value> selection, [[clang::annotate("retinue", dialect::Role::retained)]] Change change)
	{
		return [selection, change = std::move(change)]<detail::Content... Options>(Options... options) mutable
		{
			using Block = detail::Siblings<Options...>;
			return detail::OptionsView<Value, Change, Block>{
				{}, selection, std::move(change), Block{{}, {std::move(options)...}}, {}};
		};
	}

	template <std::equality_comparable Value>
	auto Picker(Binding<Value> selection)
	{
		return Picker(selection.project(), [selection](Value value) { selection.set(std::move(value)); });
	}

	// Compiler entry points deliberately separate from the concrete containers.
	struct ViewBuilder
	{
		static auto buildOperand(auto const& make)
		{
			if constexpr (std::same_as<decltype(make()), detail::Expression<detail::ShapeOperand>> && requires {
							  typename ir::LiteralFill<make().build.value>;
							  requires make().build.value.radius == 0;
						  })
			{
				using Leaf = ir::LiteralFill<make().build.value>;
				return detail::Expression{[](detail::Builder&) { return Leaf{}; }};
			}
			else return make();
		}

		template <std::invocable... Make>
		static auto buildSwitch(std::size_t selected, Make&&... cases)
		{
			detail::Choice<std::remove_cvref_t<std::invoke_result_t<Make>>...> result{};
			[&]<std::size_t... I>(std::index_sequence<I...>)
			{
				((selected == I ? void(result.content.template emplace<I + 1>(std::invoke(std::forward<Make>(cases)))) :
								  void()),
					...);
			}(std::index_sequence_for<Make...>{});
			return result;
		}

		// Evaluate before the enclosing component returns: the factory may borrow
		// locals. An empty site must not even evaluate its argument expressions.
		template <std::invocable Yes, std::invocable No>
		static auto buildEither(bool active, Yes&& yes, No&& no)
		{
			return buildSwitch(active ? 0 : 1, std::forward<Yes>(yes), std::forward<No>(no));
		}

		template <std::invocable Make>
		static auto buildEither(bool active, Make&& make)
		{
			return buildEither(active, std::forward<Make>(make), [] { return detail::Siblings<>{}; });
		}

		template <detail::Content... Children>
		static auto buildBlock(Children... children)
		{
			return detail::Siblings<Children...>{{}, std::tuple{std::move(children)...}};
		}
	};

	inline auto Group()
	{
		return []<detail::Content... Children>(Children... children)
		{
			return ViewBuilder::buildBlock(std::move(children)...);
		};
	}

	namespace detail
	{
		template <class Cells>
		struct TableRow : Modifiers
		{
			static constexpr auto structural_slots = slots<Cells>();
			Cells cells;

			void mount(Builder& out, std::size_t site, std::uint64_t key) &&
			{
				std::move(cells).expand(out, site, key, std::identity{});
			}
		};

		template <class Row>
		struct CollectRow
		{
			Row row;
			ir::Table& table;
			std::size_t start;
			void keyed(Builder& out, std::size_t site, std::uint64_t key) &&
			{
				auto before = out.cursor();
				std::move(row).mount(out, site, key);
				if (out.cursor() != before) table.ends.push_back(out.cursor() - start);
			}
		};
	} // namespace detail

	inline auto GridRow()
	{
		return []<detail::Content... Cells>(Cells... cells)
		{
			using Row = detail::TableRow<detail::Siblings<Cells...>>;
			return Row{{}, ViewBuilder::buildBlock(std::move(cells)...)};
		};
	}

	inline auto Grid(GridOptions style = {})
	{
		return [style = std::move(style)]<detail::Content... Rows>(Rows... rows) mutable
		{
			return detail::Expression{[style = std::move(style), content = ViewBuilder::buildBlock(std::move(rows)...)](
										  detail::Builder& out) mutable
				{
					auto first = out.cursor();
					ir::Table table{std::move(style), {}};
					std::move(content).expand(out, out.site(detail::slots<decltype(content)>()), std::nullopt,
						[&](auto row) { return detail::CollectRow{std::move(row), table, first}; });
					return ir::block(std::move(table), std::tuple{ir::leaf(ir::Mount{first, out.cursor() - first})});
				}};
		};
	}

	inline auto ViewThatFits(Axis axis = Axis::both)
	{
		return [axis]<detail::Content... Options>(Options... options)
		{
			// Give selection a region of its own. The chosen mount is shared by
			// paint, inspection and input, including when the proposal changes.
			static constexpr auto adaptive = detail::factory(
				[](Axis axis, auto content) { return detail::stack(ir::Fit{axis}, std::move(content)); });
			return adaptive(axis, ViewBuilder::buildBlock(std::move(options)...));
		};
	}

	namespace detail
	{
		template <class T>
		concept RowID = std::integral<std::remove_cvref_t<T>> || std::is_enum_v<std::remove_cvref_t<T>> ||
		                std::convertible_to<T, std::string_view>;

		// Retained addresses are local to the mount. Never keep a borrowed
		// string or use the address of a row as its identity.
		std::uint64_t rowKey(RowID auto const& value)
		{
			if constexpr (std::convertible_to<decltype(value), std::string_view>)
				return std::hash<std::string_view>{}(value);
			else return static_cast<std::uint64_t>(value);
		}

		inline constexpr auto rowID = [](auto const& row) -> decltype(auto)
		{
			if constexpr (requires { row.id(); }) return row.id();
			else return (row.id);
		};
	} // namespace detail

	template <class T>
	concept Identifiable = requires(T const& row) {
		{ row.id } -> detail::RowID;
	} || requires(T const& row) {
		{ row.id() } -> detail::RowID;
	};

	struct ByPosition
	{
	};
	inline constexpr ByPosition byPosition{};

	// Build owned child values inside the calling body's lifetime. No borrowing
	// row factory survives the return, and no unselected branch is constructed.
	template <class Range, class Key, class Build>
		requires std::ranges::input_range<Range const>
	auto ForEach(Range const& values, Key key, Build build)
	{
		auto make = [&](auto const& row, std::size_t index)
		{
			if constexpr (std::invocable<Build&, decltype(row)>) return std::invoke(build, row);
			else return std::invoke(build, row, index);
		};
		using Child = decltype(make(*std::ranges::begin(values), 0));
		std::vector<std::pair<std::uint64_t, Child>> children;
		if constexpr (std::ranges::sized_range<Range const>) children.reserve(std::ranges::size(values));
		for (auto const& row : values)
		{
			auto index = children.size();
			if constexpr (std::same_as<Key, ByPosition>) children.emplace_back(index, make(row, index));
			else children.emplace_back(detail::rowKey(std::invoke(key, row)), make(row, index));
		}
		return detail::Repeated<Child>{{}, std::move(children)};
	}

	template <class Range, class Build>
		requires std::ranges::input_range<Range const> && Identifiable<std::ranges::range_value_t<Range const>>
	auto ForEach(Range const& values, Build build)
	{
		return ForEach(values, detail::rowID, std::move(build));
	}

	// Position is a valid key for fixed slots, never the implicit identity
	// of an arbitrary collection.
	template <std::integral Count, class Key, class Build>
	auto ForEach(Count count, Key key, Build build)
	{
		auto end = count > 0 ? std::size_t(count) : 0;
		return ForEach(std::views::iota(std::size_t{}, end), std::move(key), std::move(build));
	}

	template <std::integral Count, class Build>
	auto ForEach(Count count, Build build)
	{
		return ForEach(count, byPosition, std::move(build));
	}

	// An exit keeps its last accepted value and position, not the source view.
	// Only the live child can extend its source's hover region with hoverContent.
	template <class Key, class Body>
	auto HoverPreview(HoverState<Key> source, Animation opening, Animation closing,
		[[clang::annotate("retinue", dialect::Role::retained)]] Body body)
	{
		using Active = typename HoverState<Key>::Active;
		struct Item
		{
			Active hit;
			detail::AnimatedScalar phase{};
			bool live{};
			double amount{};
		};
		using Items = std::vector<Item>;
		return TimelineView(
			[source, opening, closing, body = std::move(body)](TimelineContext& tick)
			{
				auto& items = *ui::state<"hover-preview">([] { return std::make_shared<Items>(); })();
				auto& active = source();
				auto current = [&](auto& item)
				{
					return active && item.hit.source == active->source;
				};
				auto it = std::ranges::find_if(items, current);
				if (it != items.end())
				{
					it->hit = *active;
					std::rotate(it, it + 1, items.end());
				}
				else if (active) items.push_back({*active});
				bool reduced = reducedMotion();
				for (auto& item : items)
				{
					item.live = current(item);
					auto& timing = item.live ? opening : closing;
					if (item.phase.sample(item.live ? 1. : 0., tick.now, &timing, reduced, item.amount))
					{
						auto end = item.phase.start + item.phase.timing.duration;
						auto due = std::min(tick.now + std::chrono::milliseconds(8), end);
						if (!tick.next || due < *tick.next) tick.next = due;
					}
				}
				std::erase_if(items, [](Item const& item) { return !item.live && item.amount <= 0; });
				return ZStack(Alignment::topLeading)(ForEach(
					items, [](auto& item) { return item.hit.source.subject; }, [&](Item const& item)
					{ return std::invoke(body, item.hit, item.amount).allowsHitTesting(item.live); }));
			});
	}

	enum class WindowMode
	{
		independent,
		modal
	};

	// A peer raises on press without replacing the hit. A modal window
	// instead routes outside clicks exclusively to the dismiss action.
	template <class Order, class Activation, class Build>
	auto WindowStack(Order const& order, Activation activation, Build build, WindowMode mode = WindowMode::independent)
	{
		using enum ir::HitTesting::Mode;
		return ZStack(Alignment::topLeading)(ForEach(
			order, [](auto id) { return static_cast<std::uint64_t>(id); },
			[&](auto id)
			{
				auto background = mode == WindowMode::modal ? dismiss : raise;
				return build(id).inputScope(id == order.back() ? normal : background, activation(id));
			}));
	}

	namespace detail
	{
		inline bool resolve_indicator(ScrollIndicator& style, double scale)
		{
			style.minimumLength *= scale;
			style.trailingInset *= scale;
			return std::isfinite(style.minimumLength + style.trailingInset) && style.minimumLength >= 0 &&
			       style.trailingInset >= 0;
		}

		template <Content Body>
		auto scroll_content(ScrollLayout spec, Scroll position, Body child)
		{
			auto offset = position();
			auto ticket = position.revealTicket();
			return Expression{[spec, position, offset, ticket, child = std::move(child)](Builder& out) mutable
				{
					auto [w, h] = spec.limit;
					w *= out.scale;
					h *= out.scale;
					spec.track *= out.scale;
					if (!std::isfinite(w + h + offset + spec.track) || std::min({w, h, spec.track}) < 0 || w > 65535 ||
						h > 65535 || !resolve_indicator(spec.indicator, out.scale))
						out.reject({Errc::invalid, "scroll geometry"});
					auto slot = out.cursor();
					std::move(child).keyed(out, out.site(), 0);
					auto track = std::min(w, spec.track);
					auto area = std::make_shared<ScrollArea const>(
						ScrollArea{{0, 0, w - track, h}, {}, offset, 0, {w - track, 0, track, h}, {},
							out.listen(position), spec.thumb, spec.indicator, out.scale, 0, ticket});
					using enum ir::Viewport::Sizing;
					auto sizing = spec.fillHeight                 ? fill :
					              spec.fit == ScrollFit::overflow ? overflow :
					              spec.fit == ScrollFit::proposal ? bounded :
					                                                intrinsic;
					return ir::block(ir::Viewport{std::move(area), sizing}, std::tuple{ir::leaf(ir::Mount{slot})});
				}};
		}
	} // namespace detail

	struct ScrollView
	{
		ScrollLayout style;
		Scroll offset;

		// An ordinary stack is measured at the viewport width with an open vertical
		// proposal. Only uniform, potentially unbounded collections need LazyVGrid.
		template <detail::Content Content>
		auto operator()(Content content) &&
		{
			static constexpr auto viewport =
				detail::factory([](ScrollLayout spec, Scroll position, Content const& child)
					{ return detail::scroll_content(spec, position, child); });
			return viewport(style, std::move(offset), std::move(content));
		}

		// The limit includes both fixed insets. They stay outside the moving clip.
		template <detail::Content Header, detail::Content Body, detail::Content Footer>
		auto operator()(Header header, Body content, Footer footer) &&
		{
			static constexpr auto viewport = detail::factory(
				[](ScrollLayout spec, Scroll position, Header const& top, Body const& child, Footer const& bottom)
				{
					return detail::stack(
						ir::Column{{}, spec.limit.height}, top, detail::scroll_content(spec, position, child), bottom);
				});
			return viewport(style, std::move(offset), std::move(header), std::move(content), std::move(footer));
		}
	};

	template <class T>
	using Collection = std::shared_ptr<std::vector<T> const>;

	// Scrolling changes placement on every tick, but the collection's invocation
	// changes only at an interval boundary. Keys belong to data, not visible slots.
	template <class T, class Key, class Build>
	auto LazyVGrid(GridLayout style, Scroll offset, Collection<T> data,
		[[clang::annotate("retinue", dialect::Role::retained)]] Key key,
		[[clang::annotate("retinue", dialect::Role::retained)]] Build build)
	{
		// Capturing closures are not equality-comparable. Give the immutable
		// declaration a lifetime distinct from the sampled scroll position.
		struct Declaration
		{
			Collection<T> items;
			Key identity;
			Build make;
		};
		using Source = std::shared_ptr<Declaration const>;
		static constexpr auto cells = detail::factory(
			[](ir::Matrix matrix, Source const& source, std::size_t end)
			{
				return detail::Expression{[=](detail::Builder& out)
					{
						auto const& [items, identity, make] = *source;
						auto key = [&](std::size_t i)
						{
							return detail::rowKey(std::invoke(identity, (*items)[i]));
						};
						auto build = [&](std::size_t i)
						{
							auto& value = (*items)[i];
							if constexpr (std::invocable<Build const&, T const&, Size>)
							{
								// The matrix is resolved in surface units, child views author in points.
								Size proposal{matrix.cell.width / out.scale, matrix.cell.height / out.scale};
								return std::invoke(make, value, proposal);
							}
							else return std::invoke(make, value);
						};
						return ir::block(matrix, std::tuple{ir::leaf(out.grid(matrix, end, source, key, build))});
					}};
			});
		static constexpr auto viewport = detail::factory(
			[](GridLayout grid, Scroll const& position, Source const& source)
			{
				auto scroll = position();
				return detail::Expression{[=](detail::Builder& out) mutable
					{
						// Offsets and pointer deltas already use surface coordinates.
						auto extent = [&](Size& size)
						{
							size.width *= out.scale;
							size.height *= out.scale;
						};
						extent(grid.viewport);
						extent(grid.minimum_cell);
						extent(grid.gap);
						ir::resolve(grid.inset, out.scale);
						grid.track *= out.scale;
						auto [w, h] = grid.viewport;
						auto [dx, dy] = grid.gap;
						auto [top, right, bottom, left] = grid.inset;
						auto [minimum, height] = grid.minimum_cell;
						if (!source->items || !std::isfinite(scroll) ||
							!std::isfinite(
								w + h + dx + dy + minimum + height + top + right + bottom + left + grid.track) ||
							w < 0 || h < 0 || dx < 0 || dy < 0 || minimum < 1 || height < 1 || grid.track < 0 ||
							!detail::resolve_indicator(grid.indicator, out.scale) ||
							std::min({top, right, bottom, left}) < 0 || w > 65535 || h > 65535)
						{
							out.reject({Errc::invalid, "grid geometry"});
							return ir::block(ir::Viewport{}, std::tuple{ir::leaf(ir::Mount{0, 0})});
						}
						double track = std::min(grid.track, w);
						double available = std::max(0., w - track - left - right);
						auto columns = std::size_t(std::max(1., std::floor((available + dx) / (minimum + dx))));
						double width = (available + dx) / columns - dx;
						auto count = source->items->size();
						auto rows = count / columns + (count % columns != 0);
						double pitch = height + dy;
						double content = top + bottom + rows * pitch - (rows ? dy : 0.);
						double maximum = std::max(0., content - h);
						double y = std::clamp(scroll, 0., maximum);
						detail::GridRows bands{top, pitch, dy, columns, count};
						auto range = bands.visible(y, y + h);
						auto area =
							ir::scroll_area({grid.viewport, track, grid.thumb, grid.indicator}, out.listen(position), y,
								content, {left, top + (range.first / columns) * pitch}, out.scale, 0, bands);
						auto body =
							cells(ir::Matrix{{width, height}, grid.gap, columns, range.first}, source, range.end);
						return ir::block(ir::Viewport{std::move(area)}, std::tuple{std::move(body).bind(out)});
					}};
			});
		return viewport(style, std::move(offset),
			std::make_shared<Declaration const>(std::move(data), std::move(key), std::move(build)));
	}

	template <Identifiable T, class Build>
	auto LazyVGrid(GridLayout style, Scroll offset, Collection<T> data,
		[[clang::annotate("retinue", dialect::Role::retained)]] Build build)
	{
		return LazyVGrid(style, std::move(offset), std::move(data), detail::rowID, std::move(build));
	}

} // namespace retinue::ui

namespace retinue::ui::detail
{
	// Structural, like an authored if/else: only the selected branch consumes
	// the view, and each branch has its own stable range of child sites.
	auto Modifiers::when(this auto self, bool active, auto transform)
	{
		return ViewBuilder::buildEither(
			active, [&] { return std::invoke(transform, std::move(self)); }, [&] { return std::move(self); });
	}
} // namespace retinue::ui::detail
