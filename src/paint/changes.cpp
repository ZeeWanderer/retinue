module;

#include <algorithm>
#include <cstddef>
#include <expected>
#include <memory>
#include <span>
#include <utility>
#include <variant>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster;
import :text_batches_p;
import retinue.compute;

namespace retinue::paint
{
	namespace
	{

		struct Changes
		{
			double scale;
			Damage& pixels;

			void include(Rect r, Point origin, Rect clip) const
			{
				r = r.offset(origin).intersect(clip);
				if (!r.empty()) pixels.include({r.x * scale, r.y * scale, r.width * scale, r.height * scale});
			}

			void add(Op const& op, Point origin, Rect clip) const
			{
				include(std::visit([](auto const& item) { return item.bounds(); }, op), origin, clip);
			}

			// Cutting through a glyph can change antialiasing at the clip edge.
			// In a rich label, invalidate the whole changed fill, not one digit.
			bool compareText(Label const& a, Label const& b, Point origin, Rect clip) const
			{
				auto& before = a.content->runs;
				auto& after = b.content->runs;
				if (a.color.uniform() || a.origin != b.origin || before.size() != after.size()) return false;
				Rect dirty{};
				for (std::size_t i = 0; i < before.size(); ++i)
				{
					auto& x = before[i];
					auto& y = after[i];
					// Independently shaped paragraphs can own distinct BLFont handles.
					if (x.glyphs.size() != y.glyphs.size() || x.font.face() != y.font.face() ||
						x.font.size() != y.font.size() || x.font.variation_settings() != y.font.variation_settings() ||
						x.font.feature_settings() != y.font.feature_settings())
						return false;
					auto& m = x.font.metrics();
					for (std::size_t j = 0; j < x.glyphs.size();)
					{
						auto left = detail::next_batch(x, a.color, j);
						auto right = detail::next_batch(y, b.color, j);
						if (left.glyphs.size() != right.glyphs.size()) return false;
						bool changed = left.color != right.color;
						for (auto const& glyph : left.glyphs)
						{
							auto& next = y.glyphs[j++];
							if (glyph.position.x != next.position.x || glyph.position.y != next.position.y)
								return false;
							changed |= glyph.id != next.id;
						}
						if (!changed) continue;
						for (auto const& glyph : left.glyphs)
							dirty = dirty.enclosing({glyph.position.x + m.x_min, glyph.position.y + m.y_min,
								m.x_max - m.x_min, m.y_max - m.y_min});
					}
				}
				include(dirty, origin + a.origin, clip);
				return true;
			}

			void compare(List const& before, List const& after, Point origin, Rect clip) const
			{
				if (&before == &after || clip.empty()) return;
				auto a = before.ops(), b = after.ops();
				while (!a.empty() && !b.empty() && a.back() == b.back())
				{
					a = a.first(a.size() - 1);
					b = b.first(b.size() - 1);
				}
				std::size_t i = 0;
				for (; i < std::min(a.size(), b.size()); ++i)
				{
					if (a[i] == b[i]) continue;
					if (auto old = std::get_if<Label>(&a[i]))
						if (auto next = std::get_if<Label>(&b[i]); next && compareText(*old, *next, origin, clip))
							continue;
					auto x = std::get_if<Placement>(&a[i]), y = std::get_if<Placement>(&b[i]);
					if (x && y && x->origin == y->origin && x->clip == y->clip && !x->child->mask() &&
						!y->child->mask() && x->opacity == 1 && y->opacity == 1)
					{
						auto visible = x->clip ? clip.intersect(x->clip->offset(origin)) : clip;
						compare(*x->child, *y->child, origin + x->origin, visible);
					}
					else
					{
						// Removal, movement and isolation can expose ink below the old bounds.
						add(a[i], origin, clip);
						add(b[i], origin, clip);
					}
				}
				for (auto& op : a.subspan(i)) add(op, origin, clip);
				for (auto& op : b.subspan(i)) add(op, origin, clip);
			}
		};

	} // namespace

	Result<Candidate> Pass::render(compute::Team& team, Scene const& accepted, Scene next) &&
	{
		if (!next) return fail(Errc::invalid, "missing scene");
		auto size = buffer_.size_;
		auto boxes = changes_.boxes();
		bool full = boxes.size() == 1 && !boxes[0].x1 && !boxes[0].y1 && boxes[0].x2 == size.width &&
		            boxes[0].y2 == size.height;
		if (accepted && !full)
		{
			Changes{scale_, changes_}.compare(*accepted, *next, {}, {0, 0, size.width / scale_, size.height / scale_});
			changes_.clip(size);
		}
		else if (!full)
		{
			changes_ = Damage(size);
		}
		if (auto result = changes_.status(); !result) return std::unexpected(result.error());
		repairs_.merge(changes_);
		if (auto result = repairs_.status(); !result) return std::unexpected(result.error());
		auto repair = repairs_.boxes();
		stable_ = accepted == next && repair.size() == 1 && !repair[0].x1 && !repair[0].y1 &&
		          repair[0].x2 == size.width && repair[0].y2 == size.height;
		compute::Graph work;
		auto target = std::move(*this).encode(work, std::move(next));
		return std::move(work).resolve(team, target);
	}

} // namespace retinue::paint
