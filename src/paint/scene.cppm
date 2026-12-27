module;

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

export module retinue.scene;
export import retinue.media;

export namespace retinue::paint
{

	struct Shape
	{
		Rect rect;
		Color color;
		double radius{};
		double stroke{}; // Centered on the outline. Zero fills the interior.
		[[nodiscard]] Rect bounds() const
		{
			return rect.expand(stroke / 2);
		}
		bool operator==(Shape const&) const = default;
	};

	class List;
	using Scene = std::shared_ptr<List const>;

	struct Placement
	{
		Scene child;
		Point origin;
		std::optional<Rect> clip; // In the parent's coordinate system.
		double opacity;
		[[nodiscard]] Rect bounds() const;
		bool operator==(Placement const&) const = default;
	};

	struct Label
	{
		Text content;
		Point origin;
		Color color;
		[[nodiscard]] Rect bounds() const
		{
			return content->ink.offset(origin);
		}
		bool operator==(Label const&) const = default;
	};

	struct Picture
	{
		Asset image;
		Rect rect;
		double radius{};
		Interpolation interpolation{};
		[[nodiscard]] Rect bounds() const
		{
			return rect;
		}
		bool operator==(Picture const&) const = default;
	};

	struct VectorPath
	{
		Path path;
		Point origin;
		Color color;
		Rect ink;
		[[nodiscard]] Rect bounds() const
		{
			return ink.offset(origin);
		}
		double stroke;
		bool operator==(VectorPath const&) const = default;
	};

	struct InnerShadow
	{
		Rect rect;
		Color color;
		double blur, spread, radius;
		[[nodiscard]] Rect bounds() const
		{
			return rect;
		}
		bool operator==(InnerShadow const&) const = default;
	};

	struct VerticalFade
	{
		Rect rect;
		Color color;
		bool from_bottom{};
		Rect bounds() const
		{
			return rect;
		}
		bool operator==(VerticalFade const&) const = default;
	};

	using Op = std::variant<Shape, Placement, Label, Picture, VectorPath, InnerShadow, VerticalFade>;

	// These are counts, not a prediction. A parent keeps a componentwise
	// upper bound for any ONE descendant, never their aggregate cost.
	struct Work
	{
		std::uint32_t fills{}, outlines{}, glyphs{};
		void include(Work child)
		{
			fills = std::max(fills, child.fills);
			outlines = std::max(outlines, child.outlines);
			glyphs = std::max(glyphs, child.glyphs);
		}
	};

	struct InkFacts
	{
		Work local, descendants;
		bool isolation{}, opaque_base{};
	};

	class List
	{
	public:
		[[nodiscard]] Rect bounds() const
		{
			return bounds_;
		}
		[[nodiscard]] std::span<Op const> ops() const
		{
			return ops_;
		}
		[[nodiscard]] Scene const& mask() const
		{
			return mask_;
		}
		[[nodiscard]] InkFacts const& facts() const
		{
			return facts_;
		}

	private:
		friend class Recorder;
		Rect bounds_;
		Scene mask_;
		std::vector<Op> ops_;
		InkFacts facts_;
	};

	inline Rect Placement::bounds() const
	{
		auto ink = child->bounds().offset(origin);
		return clip ? ink.intersect(*clip) : ink;
	}

	// Only the recorder mutates a local list. Moving an instance changes a placement
	// in the parent and never rewrites the child's paint or bounds.
	class Recorder
	{
	public:
		void fade(VerticalFade fade)
		{
			if (fade.rect.empty() || !(fade.color.argb >> 24)) return;
			++list_.facts_.local.fills;
			append(fade.bounds(), fade);
		}
		void inner_shadow(InnerShadow shadow)
		{
			if (!std::isfinite(shadow.blur + shadow.spread + shadow.radius) || shadow.blur < 0 || shadow.spread < 0 ||
				shadow.radius < 0)
				return reject("inner shadow");
			if (shadow.rect.empty() || !(shadow.color.argb >> 24) || !(shadow.blur + shadow.spread)) return;
			shadow.radius = std::min({shadow.radius, shadow.rect.width / 2, shadow.rect.height / 2});
			++list_.facts_.local.outlines;
			append(shadow.bounds(), shadow);
		}
		void vector(Path const& path, Point at, Color color, double stroke)
		{
			if (!std::isfinite(stroke) || stroke < 0) return reject("path outline");
			if (!(color.argb >> 24)) return;
			auto ink = path.bounds();
			if (!ink)
			{
				status_ = std::unexpected(ink.error());
				return;
			}
			// Round joins and flat ends stay within this expansion. A straight
			// horizontal or vertical stroke has zero area before expansion.
			if (stroke && !path.empty()) *ink = ink->expand(stroke / 2);
			if (ink->empty()) return;
			++list_.facts_.local.outlines;
			append(ink->offset(at), VectorPath{path, at, color, *ink, stroke});
		}
		void draw(Shape shape)
		{
			if (!std::isfinite(shape.stroke) || !std::isfinite(shape.radius) || shape.stroke < 0 || shape.radius < 0)
				return reject("shape outline");
			if (shape.rect.empty() || !(shape.color.argb >> 24)) return;
			if (shape.radius || shape.stroke) ++list_.facts_.local.outlines;
			else ++list_.facts_.local.fills;
			append(shape.bounds(), shape);
		}
		void place(Scene child, Point origin = {}, std::optional<Rect> clip = {}, double opacity = 1)
		{
			if (!child) return reject("child list");
			if (!(opacity >= 0 && opacity <= 1)) return reject("group opacity");
			if (opacity == 0) return;
			Placement part{std::move(child), origin, clip, opacity};
			auto ink = part.bounds();
			if (ink.empty()) return;
			auto const& childFacts = part.child->facts();
			list_.facts_.isolation |= opacity != 1 || childFacts.isolation;
			list_.facts_.descendants.include(childFacts.local);
			list_.facts_.descendants.include(childFacts.descendants);
			append(ink, std::move(part));
		}
		void masked(Scene content, Scene mask, Point offset)
		{
			if (!content || !mask) return reject("alpha mask");
			if (mask->bounds().empty() || content->bounds().empty()) return;
			// A contained image under a concentric opaque circle is a single
			// patterned fill. Preserve the circle's diameter, not the ink height.
			if (mask->ops().size() == 1 && content->ops().size() == 1)
			{
				auto shape = std::get_if<Shape>(&mask->ops().front());
				auto image = std::get_if<Picture>(&content->ops().front());
				if (shape && image && image->image.bitmap() && !image->radius && !shape->stroke &&
					(shape->color.argb >> 24) == 255)
				{
					auto r = shape->rect.offset(offset);
					auto dest = image->rect;
					if (r.width == r.height && shape->radius == r.width / 2 &&
						r.x + r.width / 2 == dest.x + dest.width / 2 && r.y + r.height / 2 == dest.y + dest.height / 2)
					{
						draw(Picture{image->image, dest, shape->radius, image->interpolation});
						return;
					}
				}
			}
			Recorder source, stencil;
			source.place(std::move(content));
			stencil.place(std::move(mask), offset);
			auto alpha = std::move(stencil).finish();
			if (!alpha)
			{
				status_ = std::unexpected(alpha.error());
				return;
			}
			source.list_.mask_ = std::move(*alpha);
			source.list_.bounds_ = source.list_.bounds_.intersect(source.list_.mask_->bounds());
			source.list_.facts_.isolation = true;
			auto layer = std::move(source).finish();
			if (!layer)
			{
				status_ = std::unexpected(layer.error());
				return;
			}
			place(std::move(*layer));
		}
		void draw(Label label)
		{
			if (!label.content) return reject("text layout");
			auto ink = label.bounds();
			if (ink.empty() || !(label.color.argb >> 24)) return;
			for (auto const& run : label.content->runs) list_.facts_.local.glyphs += run.glyphs.size();
			append(ink, std::move(label));
		}
		void draw(Picture picture)
		{
			auto ink = picture.rect;
			if (!ink.empty()) append(ink, std::move(picture));
		}
		[[nodiscard]] Result<Scene> finish() &&
		{
			if (!status_) return std::unexpected(status_.error());
			if (!list_.ops_.empty())
			{
				auto base = std::get_if<Shape>(&list_.ops_.front());
				list_.facts_.opaque_base = base && !base->radius && !base->stroke && base->color.argb >> 24 == 255 &&
				                           base->rect == list_.bounds_;
			}
			return std::make_shared<List const>(std::exchange(list_, {}));
		}

	private:
		template <std::size_t N>
		void reject(char const (&operation)[N])
		{
			if (status_) status_ = fail(Errc::invalid, operation);
		}
		void append(Rect ink, Op op)
		{
			if (!(std::isfinite(ink.x) && std::isfinite(ink.y) && std::isfinite(ink.right()) &&
					std::isfinite(ink.bottom())))
				return reject("nonfinite ink");
			list_.bounds_ = list_.bounds_.enclosing(ink);
			list_.ops_.push_back(std::move(op));
		}
		List list_;
		Status status_;
	};

} // namespace retinue::paint
