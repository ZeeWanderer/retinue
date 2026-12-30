module;

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.ui:edit;
import :program;
import :observation;

namespace retinue::ui::detail
{
	template <class T>
	concept FieldNumber = (std::integral<T> || std::floating_point<T>) &&
	                      requires(char const* p, T& value) { std::from_chars(p, p, value); };

	struct NumberBinding
	{
		virtual ~NumberBinding() = default;
		virtual void write(std::string_view text) = 0;
		virtual std::string format() = 0;
		bool valid{true};
	};

	template <FieldNumber T>
	struct NumericValue final : NumberBinding
	{
		Binding<T> value;
		T last{};

		explicit NumericValue(Binding<T> binding) : value(std::move(binding)) {}

		void write(std::string_view text) override
		{
			valid = false;
			if (text.empty()) return;
			T parsed{};
			auto end = text.data() + text.size();
			auto result = std::from_chars(text.data(), end, parsed);
			if (result.ec != std::errc{} || result.ptr != end) return;
			if constexpr (std::floating_point<T>)
				if (!std::isfinite(parsed)) return;
			// A callback may replace the value again. Only our own write is an echo.
			valid = true;
			last = parsed;
			value.set(parsed);
		}

		std::string format() override
		{
			last = value();
			valid = true;
			return std::format("{}", +last);
		}
	};
} // namespace retinue::ui::detail

export namespace retinue::ui
{

	enum class TextMode
	{
		line,
		paragraph,
		secure
	};
	enum class Cursor
	{
		back,
		forward,
		start,
		end
	};

	// The editable text remains a draft. Only an explicit step snaps it to the
	// next position on the grid starting at minimum, including after a paste.
	struct IntegerSteps
	{
		unsigned minimum{};
		unsigned maximum{};
		unsigned step{1};
		bool operator==(IntegerSteps const&) const = default;

		[[nodiscard]] std::optional<unsigned> next(std::string_view draft, bool increase) const
		{
			if (!step || minimum > maximum) return {};
			auto last = maximum - (maximum - minimum) % step;
			if (draft.empty()) return minimum;
			unsigned current{};
			auto end = draft.data() + draft.size();
			auto result = std::from_chars(draft.data(), end, current);
			if (result.ptr != end) return minimum;
			if (result.ec == std::errc::result_out_of_range) return last;
			if (result.ec != std::errc{} || current < minimum) return minimum;
			if (current > last) return last;
			auto remainder = (current - minimum) % step;
			if (increase)
			{
				if (current == last) return {};
				return current - remainder + step;
			}
			if (current == minimum) return {};
			return current - (remainder ? remainder : step);
		}

		bool apply(Binding<std::string> const& value, bool increase) const
		{
			auto number = next(value(), increase);
			return number && value.set(std::to_string(*number));
		}
	};

	// A controller may hold this handle independently of any view. Selection and
	// composition never notify a subscriber that reads only the committed value.
	class TextInput
	{
		struct Draft
		{
			std::string text;
			std::uint32_t cursor;
			bool operator==(Draft const&) const = default;
		};
		struct Visual
		{
			Selection range;
			std::optional<Draft> draft;
			bool focused{};
			bool operator==(Visual const&) const = default;
		};
		inline static std::atomic<std::uint64_t> next{1};
		struct State
		{
			Observable<std::string> text{std::string{}};
			Observable<Visual> visual{Visual{}};
			std::optional<Binding<std::string>> binding;
			std::unique_ptr<detail::NumberBinding> number;
			std::vector<std::uint32_t> boundaries{0};
			TextMode mode = TextMode::line;
			std::optional<double> column;
			std::uint64_t revision = next.fetch_add(1, std::memory_order_relaxed);
		};
		std::shared_ptr<State> state_ = std::make_shared<State>();
		static constexpr std::string_view bullet = "\xe2\x80\xa2";

		// Selection in the editor is in original UTF-8 bytes. A secure layout
		// contains one bullet per grapheme and uses its own byte coordinates.
		static std::uint32_t masked_offset(std::vector<std::uint32_t> const& stops, std::uint32_t byte)
		{
			return std::uint32_t(std::size_t(std::ranges::lower_bound(stops, byte) - stops.begin()) * bullet.size());
		}
		static std::string mask(std::vector<std::uint32_t> const& stops)
		{
			std::string result;
			result.reserve((stops.size() - 1) * bullet.size());
			for (std::size_t i = 1; i < stops.size(); ++i) result += bullet;
			return result;
		}

		Status replace(Selection range, std::string_view input, bool publish = true) const
		{
			auto line = text();
			line.replace(range.begin(), range.end() - range.begin(), input);
			auto stops = paint::text_boundaries(line, multiline());
			if (!stops) return std::unexpected(stops.error());
			// Joining the two sides may also join two graphemes.
			auto cursor = *std::ranges::lower_bound(*stops, range.begin() + input.size());
			state_->boundaries = std::move(*stops);
			if (state_->text.set(std::move(line))) state_->revision = next.fetch_add(1, std::memory_order_relaxed);
			if (publish && state_->binding) state_->binding->set(state_->text());
			if (publish && state_->number) state_->number->write(state_->text());
			select({cursor, cursor});
			return {};
		}

		void reflect(std::string_view value) const
		{
			if (value != text()) (void)replace({0, state_->boundaries.back()}, value, false);
		}

		std::uint32_t step(std::uint32_t at, Cursor direction) const
		{
			auto& stops = state_->boundaries;
			auto it = std::ranges::lower_bound(stops, at);
			switch (direction)
			{
			case Cursor::start: return 0;
			case Cursor::end: return stops.back();
			case Cursor::back: return it == stops.begin() ? at : *--it;
			case Cursor::forward: return ++it == stops.end() ? at : *it;
			}
			return at;
		}

	public:
		TextInput() = default;
		explicit TextInput(TextMode mode)
		{
			state_->mode = mode;
		}
		[[nodiscard]] bool multiline() const
		{
			return state_->mode == TextMode::paragraph;
		}
		[[nodiscard]] bool secure() const
		{
			return state_->mode == TextMode::secure;
		}
		void sync(Binding<std::string> binding) const
		{
			state_->number.reset();
			state_->binding = std::move(binding);
			reflect((*state_->binding)());
		}
		template <detail::FieldNumber T>
		void sync(Binding<T> binding) const
		{
			using Number = detail::NumericValue<T>;
			auto* number = dynamic_cast<Number*>(state_->number.get());
			if (number && number->value.project() == binding.project())
			{
				number->value = std::move(binding);
				// Preserve the spelling, selection and preedit across our own updates.
				if (number->value() == number->last) return;
			}
			else
			{
				state_->binding.reset();
				state_->number = std::make_unique<Number>(std::move(binding));
			}
			// A different property may have identical text but cannot inherit marked input.
			(void)replace({0, state_->boundaries.back()}, state_->number->format(), false);
		}
		// Return a handle to the same selection, composition and focus state.
		[[nodiscard]] TextInput bound(Binding<std::string> binding) const
		{
			sync(std::move(binding));
			return *this;
		}
		bool operator==(TextInput const&) const = default;
		[[nodiscard]] std::uint64_t revision() const
		{
			return state_->revision;
		}
		[[nodiscard]] std::string const& text() const
		{
			return state_->text();
		}
		[[nodiscard]] Selection selection() const
		{
			return state_->visual->range;
		}
		[[nodiscard]] bool composing() const
		{
			return state_->visual->draft.has_value();
		}
		[[nodiscard]] std::string_view selected() const
		{
			auto range = selection();
			return std::string_view(text()).substr(range.begin(), range.end() - range.begin());
		}
		[[nodiscard]] bool focused() const
		{
			return state_->visual->focused;
		}
		void focus(bool active) const
		{
			if (!active && state_->number) reflect(state_->number->format());
			auto visual = state_->visual();
			visual.focused = active;
			if (!active) visual.draft.reset();
			state_->visual.set(std::move(visual));
		}
		[[nodiscard]] bool submit() const
		{
			if (composing()) return false;
			if (!state_->number) return true;
			bool valid = state_->number->valid;
			reflect(state_->number->format());
			return valid;
		}
		bool select(Selection range) const
		{
			auto& stops = state_->boundaries;
			if (!std::ranges::binary_search(stops, range.anchor) || !std::ranges::binary_search(stops, range.cursor))
				return false;
			state_->column.reset();
			state_->visual.set({range, {}, state_->visual->focused});
			return true;
		}
		void select_all() const
		{
			select({0, state_->boundaries.back()});
		}
		void move(Cursor direction, bool extend = false) const
		{
			auto range = selection();
			if (!extend && !range.empty() && (direction == Cursor::back || direction == Cursor::forward))
				range.cursor = direction == Cursor::back ? range.begin() : range.end();
			else if (multiline() && direction == Cursor::start)
			{
				auto previous = range.cursor ? text().rfind('\n', range.cursor - 1) : std::string::npos;
				range.cursor = previous == std::string::npos ? 0 : previous + 1;
			}
			else if (multiline() && direction == Cursor::end)
			{
				auto next = text().find('\n', range.cursor);
				range.cursor = next == std::string::npos ? text().size() : next;
			}
			else range.cursor = step(range.cursor, direction);
			if (!extend) range.anchor = range.cursor;
			select(range);
		}
		bool move_row(FieldLayout const& field, int step, bool extend) const
		{
			if (!multiline() || field.revision != revision() || field.marked || composing()) return false;
			auto& lines = field.text->lines;
			auto range = selection();
			auto row = field.text->row_at(range.cursor);
			auto column = state_->column.value_or(lines[row].caret(range.cursor));
			if (step < 0 && row == 0) range.cursor = 0;
			else if (step > 0 && row + 1 == lines.size()) range.cursor = lines.back().end;
			else range.cursor = lines[step < 0 ? row - 1 : row + 1].hit(column);
			if (!extend) range.anchor = range.cursor;
			if (!select(range)) return false;
			state_->column = column;
			return true;
		}
		bool point(FieldLayout const& field, Point local, bool extend = false) const
		{
			if (field.revision != state_->revision || field.marked || composing()) return false;
			auto byte = field.text->line_at(local.y - field.offset.y).hit(local.x - field.offset.x);
			if (secure())
			{
				auto i = byte / bullet.size();
				if (i >= state_->boundaries.size()) return false;
				byte = state_->boundaries[i];
			}
			return select({extend ? selection().anchor : byte, byte});
		}
		[[nodiscard]] Status set(std::string_view text) const
		{
			return replace({0, state_->boundaries.back()}, text);
		}
		[[nodiscard]] Status commit(std::string_view text) const
		{
			return replace(selection(), text);
		}
		[[nodiscard]] Status erase(Cursor direction = Cursor::back) const
		{
			auto range = selection();
			if (range.empty()) range.cursor = step(range.cursor, direction);
			return replace(range, {});
		}
		[[nodiscard]] Status erase_around(std::uint32_t before, std::uint32_t after) const
		{
			auto range = selection();
			if (before > range.begin() || after > text().size() - range.end())
				return fail(Errc::invalid, "surrounding text extent");
			Selection outer{range.begin() - before, range.end() + after};
			auto& stops = state_->boundaries;
			if (!std::ranges::binary_search(stops, outer.begin()) || !std::ranges::binary_search(stops, outer.end()))
				return fail(Errc::invalid, "surrounding text boundary");
			if (auto status = replace(outer, selected()); !status) return status;
			select({range.anchor - before, range.cursor - before});
			return {};
		}
		void cancel() const
		{
			select(selection());
		}

		[[nodiscard]] Status preedit(std::string input, std::optional<std::uint32_t> cursor = {}) const
		{
			if (input.empty())
			{
				cancel();
				return {};
			}
			auto stops = paint::text_boundaries(input);
			if (!stops) return std::unexpected(stops.error());
			auto at = cursor.value_or(stops->back());
			if (!std::ranges::binary_search(*stops, at)) return fail(Errc::invalid, "preedit cursor");
			if (secure())
			{
				at = masked_offset(*stops, at);
				input = mask(*stops);
			}
			state_->visual.set({selection(), Draft{std::move(input), at}, state_->visual->focused});
			return {};
		}

		[[nodiscard]] ir::Field display(Action action, Typeface style, Color highlight) const
		{
			auto& visual = state_->visual();
			style.wrap = multiline();
			auto& committed = text();
			auto selection = visual.range;
			if (secure())
				selection = {masked_offset(state_->boundaries, selection.anchor),
					masked_offset(state_->boundaries, selection.cursor)};
			ir::Field field{{secure() ? mask(state_->boundaries) : committed, style}, action, selection, {},
				state_->revision, highlight, visual.focused};
			if (auto& draft = visual.draft)
			{
				auto start = selection.begin();
				field.label.text.replace(start, selection.end() - start, draft->text);
				field.marked = Selection{start, start + std::uint32_t(draft->text.size())};
				field.selection = {start + draft->cursor, start + draft->cursor};
			}
			return field;
		}
	};

} // namespace retinue::ui
