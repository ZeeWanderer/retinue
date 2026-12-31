module;

#include <algorithm>
#include <cstddef>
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
	// Identifies a draw in a mounted paint recipe, not its pixels. Collisions
	// affect preparation cost only. Zero denotes ink without a stable site.
	struct DrawSite
	{
		std::uint32_t token{};

		static DrawSite mounted(std::uint64_t region, std::uint32_t instruction)
		{
			auto hash = (region ^ (std::uint64_t(instruction) << 32)) * 0x9e3779b97f4a7c15ULL;
			return {std::uint32_t(hash >> 32) | 1u};
		}
	};

	struct Shape
	{
		Rect rect;
		Color color;
		double radius{};
		double stroke{}; // Centered on the outline. Zero fills the interior.
		DrawSite site{};
		[[nodiscard]] Rect bounds() const
		{
			return rect.expand(stroke / 2);
		}
		bool operator==(Shape const& other) const
		{
			return rect == other.rect && color == other.color && radius == other.radius && stroke == other.stroke;
		}
	};

	class List;
	using Scene = std::shared_ptr<List const>;

	class Placement
	{
		Scene child_;

	public:
		Point origin;
		std::optional<Rect> clip; // In the parent's coordinate system.
		double opacity;

		[[nodiscard]] Scene const& child() const
		{
			return child_;
		}
		[[nodiscard]] List const& replay_target() const
		{
			return *replay_;
		}
		[[nodiscard]] Rect bounds() const;
		[[nodiscard]] bool requires_isolation() const;
		[[nodiscard]] bool allows_capture() const;
		bool operator==(Placement const& other) const
		{
			return child_ == other.child_ && origin == other.origin && clip == other.clip && opacity == other.opacity;
		}

	private:
		friend class Recorder;
		Placement(Scene child, Point origin, std::optional<Rect> clip, double opacity);

		// Borrowed through the immutable child chain. Only unbound replay uses this link.
		List const* replay_;
	};

	// Overrides use logical UTF-8 byte ranges. Color belongs to the scene,
	// not the shared paragraph: recoloring never changes shaping or line breaks.
	class TextInk : public Color
	{
		struct Span
		{
			std::size_t begin, end;
			Color color;
			bool operator==(Span const&) const = default;
		};
		std::vector<Span> spans_;

	public:
		constexpr TextInk(Color base) : Color(base) {}
		constexpr TextInk(std::uint32_t value = 0) : Color{value} {}
		bool operator==(TextInk const&) const = default;

		void append(std::size_t begin, std::size_t end, Color color)
		{
			if (begin >= end || (!spans_.empty() && begin < spans_.back().end)) return;
			if (!spans_.empty() && spans_.back().end == begin && spans_.back().color == color) spans_.back().end = end;
			else spans_.push_back({begin, end, color});
		}
		[[nodiscard]] bool uniform() const
		{
			return spans_.empty();
		}
		[[nodiscard]] Color at(std::uint32_t cluster) const
		{
			auto next = std::ranges::upper_bound(spans_, cluster, {}, &Span::end);
			if (next != spans_.end() && next->begin <= cluster) return next->color;
			return *this;
		}
	};

	struct Label
	{
		Text content;
		Point origin;
		TextInk color;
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
		DrawSite site{};
		[[nodiscard]] Rect bounds() const
		{
			return rect;
		}
		bool operator==(Picture const& other) const
		{
			return image == other.image && rect == other.rect && radius == other.radius &&
			       interpolation == other.interpolation;
		}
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
		DrawSite site{};
		[[nodiscard]] Rect bounds() const
		{
			return rect;
		}
		bool operator==(InnerShadow const& other) const
		{
			return rect == other.rect && color == other.color && blur == other.blur && spread == other.spread &&
			       radius == other.radius;
		}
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

	// A mask remains an isolated composition until its device crop is known.
	struct Mask
	{
		Scene stencil;
		Point offset;
		std::optional<Picture> circle;
	};

	struct InkFacts
	{
		Work local, descendants;
		// A repair contained by this operation may skip the preceding span.
		std::uint32_t restart{};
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
		[[nodiscard]] Mask const* mask() const
		{
			return mask_.get();
		}
		[[nodiscard]] InkFacts const& facts() const
		{
			return facts_;
		}

	private:
		friend class Recorder;
		Rect bounds_;
		std::shared_ptr<Mask const> mask_;
		std::vector<Op> ops_;
		InkFacts facts_;
	};

	inline Placement::Placement(Scene child, Point origin, std::optional<Rect> clip, double opacity)
		: child_(std::move(child)), origin(origin), clip(clip), opacity(opacity), replay_(child_.get())
	{
		// A sole identity mount has the same bounds and crop. Inherit its already
		// resolved link, but never bypass a possible binding, even on a cold frame.
		auto ops = child_->ops();
		if (ops.size() != 1 || child_->mask()) return;
		auto next = std::get_if<Placement>(&ops.front());
		if (next && !next->clip && next->origin == Point{} && !next->requires_isolation() && !next->allows_capture())
			replay_ = next->replay_;
	}

	inline Rect Placement::bounds() const
	{
		auto ink = child_->bounds().offset(origin);
		return clip ? ink.intersect(*clip) : ink;
	}

	inline bool Placement::requires_isolation() const
	{
		return opacity != 1 || child_->mask();
	}

	inline bool Placement::allows_capture() const
	{
		// Flattening transparent edges first changes compositing rounding.
		// Cost, nested producers and device coverage are checked by the compiler.
		return opacity == 1 && child_->facts().opaque_base;
	}

	// Only the recorder mutates a local list. Moving an instance changes a placement
	// in the parent and never rewrites the child's paint or bounds.
	class Recorder
	{
	public:
		// Color-only updates preserve geometry and work counts. finish() still
		// recomputes base opacity. Elision must go through ordinary recording.
		static Recorder editing(List const& source)
		{
			Recorder recorder;
			recorder.list_ = source;
			return recorder;
		}
		[[nodiscard]] bool recolor(std::size_t index, Color color)
		{
			if (index >= list_.ops_.size() || !(color.argb >> 24)) return false;
			auto shape = std::get_if<Shape>(&list_.ops_[index]);
			if (!shape) return false;
			shape->color = color;
			if (index == list_.facts_.restart && color.argb >> 24 != 255) list_.facts_.restart = 0;
			return true;
		}
		[[nodiscard]] bool recolor(std::size_t index, TextInk const& color)
		{
			if (index >= list_.ops_.size() || (!(color.argb >> 24) && color.uniform())) return false;
			auto label = std::get_if<Label>(&list_.ops_[index]);
			if (!label) return false;
			label->color = color;
			return true;
		}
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
			if (!shape.radius && !shape.stroke && shape.color.argb >> 24 == 255)
				list_.facts_.restart = std::uint32_t(list_.ops_.size());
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
			auto const& childFacts = part.child()->facts();
			list_.facts_.isolation |= opacity != 1 || childFacts.isolation;
			list_.facts_.descendants.include(childFacts.local);
			list_.facts_.descendants.include(childFacts.descendants);
			if (opacity == 1 && childFacts.opaque_base) list_.facts_.restart = std::uint32_t(list_.ops_.size());
			append(ink, std::move(part));
		}
		void masked(Scene content, Scene mask, Point offset)
		{
			if (!content || !mask) return reject("alpha mask");
			if (mask->bounds().empty() || content->bounds().empty()) return;
			auto ink = content->bounds().intersect(mask->bounds().offset(offset));
			if (ink.empty()) return;
			auto circle = circle_fill(*content, *mask, offset);
			Recorder source;
			source.place(std::move(content));
			source.list_.mask_ = std::make_shared<Mask const>(std::move(mask), offset, std::move(circle));
			source.list_.bounds_ = ink;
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
			if (ink.empty() || (!(label.color.argb >> 24) && label.color.uniform())) return;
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
				list_.facts_.opaque_base = !list_.mask_ && base && !base->radius && !base->stroke &&
				                           base->color.argb >> 24 == 255 && base->rect == list_.bounds_;
			}
			return std::make_shared<List const>(std::exchange(list_, {}));
		}

	private:
		// Read a single semantic operand across transparent mounts once at
		// composition, not once per target, repair, or frame.
		static Op const* single(List const& fragment, Point& origin)
		{
			auto current = &fragment;
			while (!current->mask() && current->ops().size() == 1)
			{
				auto op = &current->ops().front();
				auto mount = std::get_if<Placement>(op);
				if (!mount) return op;
				if (mount->clip || mount->opacity != 1) break;
				origin = origin + mount->origin;
				current = mount->child().get();
			}
			return nullptr;
		}

		static std::optional<Picture> circle_fill(List const& content, List const& mask, Point offset)
		{
			Point origin{};
			auto shape = std::get_if<Shape>(single(mask, offset));
			auto image = std::get_if<Picture>(single(content, origin));
			if (!shape || !image || !image->image.bitmap() || image->radius || shape->stroke ||
				shape->color.argb >> 24 != 255)
				return {};
			auto r = shape->rect.offset(offset);
			auto dest = image->rect.offset(origin);
			if (r.width != r.height || shape->radius != r.width / 2 || r.x + r.width / 2 != dest.x + dest.width / 2 ||
				r.y + r.height / 2 != dest.y + dest.height / 2)
				return {};
			return Picture{image->image, dest, shape->radius, image->interpolation};
		}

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
