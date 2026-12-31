module;

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:compiler_p;
import :products_p;
import retinue.compute;
import retinue.scene;
import retinue.damage;

namespace retinue::paint::detail
{

	// Runtime admission and pruning share the same monotone estimate. Changing
	// the weights cannot invalidate the facts in a bound fragment.
	struct Policy
	{
		static constexpr unsigned threshold = 16;
		static constexpr unsigned pixels_per_unit = 1024;
		static constexpr std::size_t cost(Work work)
		{
			return work.fills + 4 * std::size_t(work.outlines) + work.glyphs;
		}
		static bool candidate(Placement const& part)
		{
			auto const& facts = part.child()->facts();
			return part.allows_capture() && !facts.isolation && cost(facts.local) >= threshold;
		}
		static bool descend(List const& list)
		{
			auto const& facts = list.facts();
			return facts.isolation || cost(facts.descendants) >= threshold;
		}
	};

	// A single geometry clip is not the product of two antialiased
	// coverages. At a fractional fitted edge only combine them when the
	// entire sampling footprint there is transparent. Bound the proof,
	// not the drawable: large or strongly minified images use isolation.
	bool independent_edges(Picture const& fill, Point origin, double scale)
	{
		auto dest = fill.rect.offset(origin);
		auto fractional = [scale](double edge)
		{
			return std::floor(edge * scale) != edge * scale;
		};
		bool x = fractional(dest.x) || fractional(dest.right());
		bool y = fractional(dest.y) || fractional(dest.bottom());
		if (!x && !y) return true;
		auto image = fill.image.bitmap();
		int w = image->width(), h = image->height();
		if (w > 512 || h > 512) return false;
		BLImageData data;
		if (image->native().get_data(&data) != BL_SUCCESS || data.format != BL_FORMAT_PRGB32) return false;
		auto row = [&](int n)
		{
			return reinterpret_cast<std::uint32_t const*>(
				static_cast<std::byte const*>(data.pixel_data) + n * data.stride);
		};
		// Half a device pixel plus the neighbouring interpolation taps.
		auto radius = [](double ratio)
		{
			return std::ceil(0.5 * ratio) + 1;
		};
		if (x)
		{
			auto depth = radius(w / (dest.width * scale));
			if (depth > 4 || depth * 2 >= w) return false;
			for (int j = 0; j < h; ++j)
			{
				auto pixels = row(j);
				for (int i = 0; i < depth; ++i)
					if (pixels[i] || pixels[w - 1 - i]) return false;
			}
		}
		if (y)
		{
			auto depth = radius(h / (dest.height * scale));
			if (depth > 4 || depth * 2 >= h) return false;
			for (int j = 0; j < depth; ++j)
			{
				auto top = row(j), bottom = row(h - 1 - j);
				for (int i = 0; i < w; ++i)
					if (top[i] || bottom[i]) return false;
			}
		}
		return true;
	}

	struct Read
	{
		BLPointI offset;
		std::size_t index;
	};

	struct Binding
	{
		Point parent;
		Rect crop;
		std::variant<Read, Picture const*> execution;
	};

	// The retained restart points only at a rectangular opaque write.
	// A fractional authored clip can leave the prefix visible underneath.
	inline std::size_t first_visible(List const& list, Point at, Rect crop, double scale, auto const& covered)
	{
		auto index = list.facts().restart;
		if (!index) return 0;
		auto const& op = list.ops()[index];
		auto bounds = std::visit([](auto const& item) { return item.bounds(); }, op).offset(at).intersect(crop);
		return covered(bounds.x * scale, bounds.y * scale, bounds.right() * scale, bounds.bottom() * scale) ? index : 0;
	}

	// Issue-local, in list coordinates: placements can share the index
	// without sharing their clips, layer bindings or restart decisions.
	class ReplayRanges
	{
		static constexpr std::size_t block = 16;
		std::unordered_map<List const*, std::vector<Rect>> index_;

	public:
		static constexpr std::size_t minimum_repairs = 8;

		std::span<Rect const> ranges(List const& list, std::size_t first)
		{
			auto ops = list.ops();
			if (ops.size() - first < 4 * block) return {};
			// Many child lists only intersect one repair. Index on revisit.
			auto [it, fresh] = index_.try_emplace(&list);
			if (fresh) return {};
			auto& boxes = it->second;
			if (boxes.empty())
			{
				boxes.resize((ops.size() + block - 1) / block);
				for (std::size_t i = 0; i < ops.size(); ++i)
				{
					auto ink = std::visit([](auto const& item) { return item.bounds(); }, ops[i]);
					boxes[i / block] = boxes[i / block].enclosing(ink);
				}
			}
			return boxes;
		}

		static std::span<Op const> next(
			std::span<Op const> ops, std::size_t& cursor, std::span<Rect const> boxes, Point origin, Rect clip)
		{
			if (boxes.empty()) return ops.subspan(std::exchange(cursor, ops.size()));
			auto hits = [&](std::size_t i)
			{
				return !boxes[i / block].offset(origin).intersect(clip).empty();
			};
			auto advance = [&]
			{
				cursor = std::min(ops.size(), (cursor / block + 1) * block);
			};
			while (cursor < ops.size() && !hits(cursor)) advance();
			auto first = cursor;
			while (cursor < ops.size() && hits(cursor)) advance();
			return ops.subspan(first, cursor - first);
		}
	};

	struct TargetPlan
	{
		Scene scene;
		Sampling view;
		std::unordered_multimap<Placement const*, Binding> bindings;
		Binding const* binding(Placement const& part, Point origin, Rect crop) const
		{
			auto [first, end] = bindings.equal_range(&part);
			for (; first != end; ++first)
				if (first->second.parent == origin && first->second.crop == crop) return &first->second;
			return nullptr;
		}
	};

	Result<Sample> isolate(compute::Team&, TargetPlan const&, Samples);

	// An optional sample is a copy of final pixels, not a producer that the
	// destination must wait for. The program owns its source through issue.
	struct Capture
	{
		Scene source;
		Sampling sampling;
		BLPointI offset;
	};

	// Retain the unvisited painter suffix at every ancestor. Only consider
	// it when a full repair has already earned a copy.
	struct Suffix
	{
		Suffix const* parent;
		std::span<Op const> later;
		Point origin;

		bool clear(Rect area, unsigned& remaining) const
		{
			for (auto p = this; p; p = p->parent)
				for (auto const& op : p->later)
				{
					if (!remaining) return false;
					--remaining;
					auto bounds = std::visit([](auto const& item) { return item.bounds(); }, op);
					if (!bounds.offset(p->origin).intersect(area).empty()) return false;
				}
			return true;
		}
	};

	// Walk only paths with mandatory groups or substantial local ink. All other nested programs remain
	// local ink, without graph nodes or an expanded per-frame command array.
	class Compiler
	{
	public:
		Compiler(compute::Graph& graph, ProductIndex const* history, Extent size)
			: graph_(graph), history_(history),
			  budget_(std::min<std::size_t>(std::size_t(size.width) * size.height, 4 * 1024 * 1024))
		{
		}

		std::shared_ptr<ProductIndex> observations;
		std::vector<Capture> captures;
		bool materialized{};
		std::size_t limit() const
		{
			return limit_;
		}

		struct Destination
		{
			TargetPlan program;
			std::vector<Source> sources;
		};

		Destination compile(Scene scene, Sampling view, Damage const* demand)
		{
			Destination target{{std::move(scene), view, {}}, {}};
			if (target.program.scene && Policy::descend(*target.program.scene) && (!demand || !demand->empty()))
			{
				walk(target, *target.program.scene, view.origin, view.bounds(), demand);
				if (demand) share(target);
			}
			// The alpha texture is the final input, in precisely the same
			// sampling space as the isolated content (including subpixel phase).
			if (auto mask = target.program.scene ? target.program.scene->mask() : nullptr)
			{
				view.origin = view.origin + mask->offset;
				target.sources.push_back(resolve(mask->stencil, view));
			}
			return target;
		}

	private:
		struct Declared
		{
			List const* source;
			Sampling sampling;
			Source value;
		};
		compute::Graph& graph_;
		ProductIndex const* history_;
		std::vector<Declared> declared_;
		std::size_t budget_;
		std::size_t const limit_{budget_};
		// Bound both suffix inspection and post-flush bandwidth. Misses keep
		// their accepted evidence and can be retried on another full repair.
		unsigned checks_{512};
		std::size_t copy_pixels_{128 * 1024};

		struct Occurrence
		{
			Placement const* part;
			Point parent;
			Rect crop;
			BLPointI offset;
		};
		struct Repeated
		{
			Sampling view;
			std::vector<Occurrence> uses;
		};
		std::vector<Repeated> candidates_;

		void bind(Destination& target, Occurrence const& use, Source input)
		{
			auto& reads = target.sources;
			auto it = std::ranges::find(reads, input);
			auto index = std::size_t(it - reads.begin());
			if (it == reads.end()) reads.push_back(input);
			target.program.bindings.emplace(use.part, Binding{use.parent, use.crop, Read{use.offset, index}});
		}

		// Only terminal opaque spans are alternatives. Otherwise replacing a
		// parent could leave orphan reads and speculative child producers.
		void share(Destination& target)
		{
			for (auto const& group : candidates_)
			{
				auto n = group.uses.size();
				if (n < 3) continue;
				auto const& scene = group.uses.front().part->child();
				auto size = group.view.size;
				auto area = std::size_t(size.width) * size.height;
				// One build and a graph join versus N avoided replays. Each
				// consumer still pays for an image command and its bandwidth.
				auto replay = Policy::cost(scene->facts().local);
				auto blit = 1 + area / Policy::pixels_per_unit;
				if (area > budget_ || (n - 1) * replay <= Policy::threshold + n * blit) continue;
				budget_ -= area;
				auto input = resolve(scene, group.view);
				for (auto const& use : group.uses) bind(target, use, input);
			}
		}

		void offer(Occurrence use, Sampling view)
		{
			if (Policy::descend(*use.part->child())) return;
			for (auto& group : candidates_)
			{
				if (group.uses.front().part->child() == use.part->child() && group.view == view)
				{
					group.uses.push_back(use);
					return;
				}
			}
			if (candidates_.size() < 32) candidates_.push_back({view, {use}});
		}

		// A full blit is paid in pixels. Avoid promoting sparse or clipped lists,
		// and avoid creating a temporary for a single tiny repair.
		bool promote(Occurrence use, Sampling sampling, Damage const& demand, Suffix const& tail)
		{
			auto const& scene = use.part->child();
			auto [x, y] = use.offset;
			auto [width, height] = sampling.size;
			auto pixels = std::size_t(width) * height;
			if (pixels > Policy::pixels_per_unit * Policy::cost(scene->facts().local)) return false;
			auto prior = history_ ? history_->lookup(scene, sampling) : nullptr;
			if (prior && !prior->pixels.is_empty())
			{
				// Every consumer pays for its blit, but all share one pinned input.
				if (declared(scene, sampling)) return true;
				if (pixels > budget_) return false;
				budget_ -= pixels;
				return true;
			}
			if (pixels > budget_) return false;
			if (std::ranges::none_of(demand.boxes(), [&](auto box)
					{ return box.x1 <= x && box.y1 <= y && box.x2 >= x + width && box.y2 >= y + height; }))
				return false;
			if (prior && prior->repairs >= 2)
			{
				if (pixels > copy_pixels_ || captures.size() >= 8) return false;
				if (std::ranges::any_of(
						captures, [&](auto const& c) { return c.source == scene && c.sampling == sampling; }))
					return false;
				auto scale = sampling.scale;
				if (!tail.clear({x / scale, y / scale, width / scale, height / scale}, checks_)) return false;
				captures.push_back({scene, sampling, {x, y}});
				copy_pixels_ -= pixels;
				budget_ -= pixels;
				return false;
			}
			offer(use, sampling);
			if (!observations) observations = std::make_shared<ProductIndex>();
			observations->remember({scene.get(), sampling}, {scene, {}, prior ? prior->repairs + 1 : 1}, budget_);
			return false;
		}

		Source const* declared(Scene const& scene, Sampling sampling) const
		{
			for (auto const& known : declared_)
			{
				if (known.source == scene.get() && known.sampling == sampling) return &known.value;
			}
			return nullptr;
		}

		Source resolve(Scene const& scene, Sampling sampling)
		{
			if (auto source = declared(scene, sampling)) return *source;
			if (history_)
			{
				auto prior = history_->lookup(scene, sampling);
				if (prior && !prior->pixels.is_empty())
					return declared_
					    .emplace_back(scene.get(), sampling, graph_.input(Sample{scene, sampling, prior->pixels}))
					    .value;
			}
			materialized = true;
			auto [program, inputs] = compile(scene, sampling, nullptr);
			auto product =
				graph_.gather<Sample>(inputs, [program = std::move(program)](compute::Team& team, Samples samples)
					{ return isolate(team, program, samples); });
			return declared_.emplace_back(scene.get(), sampling, product).value;
		}

		void walk(Destination& dest, List const& list, Point parent, Rect clip, Damage const* demand,
			Suffix const* outer = nullptr)
		{
			auto start = demand ?
			                 first_visible(list, parent, clip, dest.program.view.scale,
								 [&](double x, double y, double right, double bottom)
								 {
									 return std::ranges::all_of(demand->boxes(), [&](auto box)
										 { return x <= box.x1 && y <= box.y1 && right >= box.x2 && bottom >= box.y2; });
								 }) :
			                 0;
			Suffix tail{outer, list.ops().subspan(start), parent};
			while (!tail.later.empty())
			{
				auto const& op = tail.later.front();
				tail.later = tail.later.subspan(1);
				auto* part = std::get_if<Placement>(&op);
				if (!part) continue;
				auto const& child = part->child();
				bool optional = !part->requires_isolation();
				bool candidate = optional && demand && !dest.program.scene->mask() && Policy::candidate(*part);
				if (optional && !candidate && !Policy::descend(*child)) continue;
				auto position = parent + part->origin;
				auto visible = part->clip ? clip.intersect(part->clip->offset(parent)) : clip;
				auto bounds = child->bounds().offset(position);
				auto ink = bounds.intersect(visible);
				if (ink.empty()) continue;
				auto scale = dest.program.view.scale;
				int x = int(std::floor(ink.x * scale)), y = int(std::floor(ink.y * scale));
				int x2 = int(std::ceil(ink.right() * scale)), y2 = int(std::ceil(ink.bottom() * scale));
				if (demand && std::ranges::none_of(demand->boxes(),
								  [&](auto r) { return r.x1 < x2 && r.x2 > x && r.y1 < y2 && r.y2 > y; }))
					continue;
				Sampling sampling{{position.x - x / scale, position.y - y / scale}, {x2 - x, y2 - y}, scale};
				auto contained = visible.x * scale <= x && visible.y * scale <= y && visible.right() * scale >= x2 &&
				                 visible.bottom() * scale >= y2 && bounds.x * scale >= x && bounds.y * scale >= y &&
				                 bounds.right() * scale <= x2 && bounds.bottom() * scale <= y2;
				// A repair scissor is an integer device crop. It cannot affect
				// this decision. An authored crop can partially cover an edge,
				// so keep it outside the group unless the full footprint fits.
				if (auto mask = child->mask(); mask && mask->circle && contained && part->opacity == 1 &&
											   independent_edges(*mask->circle, position, scale))
				{
					dest.program.bindings.emplace(part, Binding{parent, visible, &*mask->circle});
					continue;
				}
				Occurrence occurrence{part, parent, visible, {x, y}};
				if (optional && (!candidate || !contained || bounds.x * scale != x || bounds.y * scale != y ||
									bounds.right() * scale != x2 || bounds.bottom() * scale != y2 ||
									!promote(occurrence, sampling, *demand, tail)))
				{
					if (Policy::descend(*child)) walk(dest, *child, position, visible, demand, &tail);
					continue;
				}
				bind(dest, occurrence, resolve(child, sampling));
			}
		}
	};

} // namespace retinue::paint::detail
