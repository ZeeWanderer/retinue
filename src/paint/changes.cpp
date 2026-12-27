module;

#include <algorithm>
#include <cstddef>
#include <expected>
#include <utility>
#include <variant>

module retinue.raster;
import retinue.compute;

namespace retinue::paint
{
	namespace
	{

		struct Changes
		{
			double scale;
			Damage& pixels;

			void add(Op const& op, Point origin, Rect clip) const
			{
				auto r = std::visit([](auto const& item) { return item.bounds(); }, op);
				r = r.offset(origin).intersect(clip);
				if (!r.empty()) pixels.include({r.x * scale, r.y * scale, r.width * scale, r.height * scale});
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
		compute::Graph work;
		auto target = std::move(*this).encode(work, std::move(next));
		return std::move(work).resolve(team, target);
	}

} // namespace retinue::paint
