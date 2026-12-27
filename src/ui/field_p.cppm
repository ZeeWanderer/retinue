module;

#include <algorithm>
#include <expected>
#include <utility>

module retinue.layout:field_p;
import retinue.ui;

namespace retinue::ui::detail
{

	FieldLayout field_layout(ir::Field const& edit, paint::Text text, Size box)
	{
		auto& line = text->lines[text->row_at(edit.selection.cursor)];
		auto x = line.caret(edit.selection.cursor);
		auto end = std::max(0., line.width + 1 - box.width);
		auto scroll = edit.focused ? std::clamp(x - .75 * box.width, 0., end) : 0.;
		Point offset{-scroll, (box.height - line.height) / 2};
		if (edit.label.style.wrap)
		{
			auto bottom = std::max(0., text->height - box.height);
			offset.y = edit.focused ? -std::clamp(line.top + line.height - box.height, 0., bottom) : 0.;
		}
		Rect caret{x - scroll, offset.y + line.top, 1, line.height};
		return {std::move(text), offset, caret, edit.revision, edit.marked.has_value()};
	}

	// Logical ranges can produce several disconnected visual runs in bidi text.
	void marks(paint::Recorder& out, FieldLayout const& layout, Selection range, paint::TextLine const& line, double y,
		double height, Color color)
	{
		Rect run;
		for (auto& c : line.clusters)
		{
			if (c.end <= range.begin() || c.begin >= range.end()) continue;
			auto left = std::min(c.leading, c.trailing) + layout.offset.x;
			auto right = std::max(c.leading, c.trailing) + layout.offset.x;
			Rect current{left, y, right - left, height};
			if (!run.empty() && (run.right() < left || run.x > right))
			{
				out.draw(paint::Shape{run, color});
				run = {};
			}
			run = run.enclosing(current);
		}
		if (!run.empty()) out.draw(paint::Shape{run, color});
	}

	Status draw_field(paint::Recorder& canvas, ir::Field const& edit, FieldLayout const& layout, Rect box)
	{
		paint::Recorder inner;
		if (edit.focused && !edit.selection.empty())
			for (auto& line : layout.text->lines)
			{
				if (line.end < edit.selection.begin() || line.begin >= edit.selection.end()) continue;
				marks(inner, layout, edit.selection, line, layout.offset.y + line.top, line.height, edit.highlight);
			}
		auto color = edit.label.style.color;
		inner.draw(paint::Label{layout.text, layout.offset, color});
		if (edit.marked)
		{
			for (auto& line : layout.text->lines)
				marks(inner, layout, *edit.marked, line, layout.offset.y + line.baseline + 1, 1, color);
		}
		if (edit.focused && edit.selection.empty()) inner.draw(paint::Shape{layout.caret, color});
		auto ink = std::move(inner).finish();
		if (!ink) return std::unexpected(ink.error());
		canvas.place(std::move(*ink), {box.x, box.y}, box);
		return {};
	}

} // namespace retinue::ui::detail
