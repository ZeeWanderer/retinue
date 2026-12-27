module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:layers_p;
import :stamps_p;
import retinue.compute;
import retinue.scene;
import retinue.damage;

namespace retinue::paint::detail
{

	// Runtime admission and pruning share the same monotone estimate. Changing
	// the weights cannot invalidate the facts in a retained display list.
	struct LayerPolicy
	{
		static constexpr unsigned threshold = 16;
		static constexpr unsigned pixels_per_unit = 1024;
		static constexpr std::size_t cost(Work work)
		{
			return work.fills + 4 * std::size_t(work.outlines) + work.glyphs;
		}
		static bool candidate(List const& list)
		{
			auto const& facts = list.facts();
			// Flattening transparent edges first changes compositing rounding.
			return !facts.isolation && facts.opaque_base && cost(facts.local) >= threshold;
		}
		static bool descend(List const& list)
		{
			auto const& facts = list.facts();
			return facts.isolation || cost(facts.descendants) >= threshold;
		}
	};

	// Relative placement encodes the crop and subpixel phase, not the whole
	// translation. Opacity is a property of the consumer, not its input image.
	struct Sampling
	{
		Point origin;
		Extent size;
		double scale;
		bool operator==(Sampling const&) const = default;

		Rect bounds() const
		{
			return {0, 0, size.width / scale, size.height / scale};
		}
	};

	struct Sample
	{
		std::weak_ptr<List const> source;
		Sampling sampling;
		BLImage pixels;
	};

	// Selection depends on actual repair demand. A stationary scene is not
	// evidence of replay, and an unpresented candidate never trains the next pass.
	struct Residency
	{
		// One source can contribute hundreds of crops or fractional phases
		// during motion. Do not walk those variants to import a single sample.
		struct Key
		{
			List const* source;
			Sampling view;
			bool operator==(Key const&) const = default;
		};
		struct Hash
		{
			std::size_t operator()(Key const& key) const noexcept
			{
				auto h = std::hash<List const*>{}(key.source);
				auto mix = [&](std::size_t value)
				{
					h ^= value + 0x9e3779b9u + (h << 6) + (h >> 2);
				};
				mix(std::hash<double>{}(key.view.origin.x));
				mix(std::hash<double>{}(key.view.origin.y));
				mix(key.view.size.width);
				mix(key.view.size.height);
				mix(std::hash<double>{}(key.view.scale));
				return h;
			}
		};
		struct Entry
		{
			std::weak_ptr<List const> source;
			BLImage pixels;
			unsigned repairs;
		};
		// The admission order, not hash iteration or source addresses, decides
		// which older samples fit. One-based links survive vector growth. The
		// index is append-only and bounded, so it needs no per-entry allocation.
		static constexpr unsigned capacity = 1024;
		struct Record
		{
			Key key;
			Entry entry;
			std::uint16_t next;
		};
		std::vector<Record> entries;
		std::array<std::uint16_t, capacity / 2> heads{};
		std::size_t pixels{};
		StampHistory stamps;

		Entry const* find(Key const& key, std::uint16_t link) const
		{
			while (link)
			{
				auto& record = entries[link - 1];
				if (record.key == key) return &record.entry;
				link = record.next;
			}
			return nullptr;
		}

		Entry const* lookup(Scene const& scene, Sampling const& view) const
		{
			Key key{scene.get(), view};
			auto entry = find(key, heads[Hash{}(key) % heads.size()]);
			return entry && entry->source.lock() == scene ? entry : nullptr;
		}

		void remember(Key const& key, Entry const& entry, std::size_t budget)
		{
			if (entries.size() >= capacity || entry.source.expired()) return;
			auto [w, h] = key.view.size;
			auto cost = entry.pixels.is_empty() ? 0 : std::size_t(w) * h;
			if (pixels + cost > budget) return;
			auto& head = heads[Hash{}(key) % heads.size()];
			if (find(key, head)) return;
			entries.push_back({key, entry, head});
			head = std::uint16_t(entries.size());
			pixels += cost;
		}

		void inherit(Residency const& old, std::size_t budget)
		{
			for (auto& record : old.entries) remember(record.key, record.entry, budget);
		}

		bool live() const
		{
			return std::ranges::none_of(entries, [](auto& record) { return record.entry.source.expired(); });
		}
	};
	using Samples = compute::Reads<Sample>;
	using Source = compute::Product<Sample>;

	struct Binding
	{
		Point parent;
		Rect crop;
		BLPointI offset;
		std::size_t index;
	};

	struct Program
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

	Result<Sample> isolate(compute::Team&, Program const&, Samples);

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
		Compiler(compute::Graph& graph, Residency const* history, Extent size)
			: graph_(graph), history_(history),
			  budget_(std::min<std::size_t>(std::size_t(size.width) * size.height, 4 * 1024 * 1024))
		{
		}

		std::shared_ptr<Residency> observations;
		std::vector<Capture> captures;
		bool materialized{};
		std::size_t limit() const
		{
			return limit_;
		}

		struct Destination
		{
			Program program;
			std::vector<Source> sources;
		};

		Destination compile(Scene scene, Sampling view, Damage const* demand)
		{
			Destination target{{std::move(scene), view, {}}, {}};
			if (target.program.scene && LayerPolicy::descend(*target.program.scene) && (!demand || !demand->empty()))
			{
				walk(target, *target.program.scene, view.origin, view.bounds(), demand);
			}
			// The alpha texture is the final input, in precisely the same
			// sampling space as the isolated content (including subpixel phase).
			if (target.program.scene && target.program.scene->mask())
				target.sources.push_back(resolve(target.program.scene->mask(), view));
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
		Residency const* history_;
		std::vector<Declared> declared_;
		std::size_t budget_;
		std::size_t const limit_{budget_};
		// Bound both suffix inspection and post-flush bandwidth. Misses keep
		// their accepted evidence and can be retried on another full repair.
		unsigned checks_{512};
		std::size_t copy_pixels_{128 * 1024};

		// A full blit is paid in pixels. Avoid promoting sparse or clipped lists,
		// and avoid creating a temporary for a single tiny repair.
		bool promote(Scene const& scene, Sampling sampling, int x, int y, Damage const& demand, Suffix const& tail)
		{
			auto [width, height] = sampling.size;
			auto pixels = std::size_t(width) * height;
			if (pixels > budget_ || pixels > LayerPolicy::pixels_per_unit * LayerPolicy::cost(scene->facts().local))
				return false;
			auto prior = history_ ? history_->lookup(scene, sampling) : nullptr;
			if (prior && !prior->pixels.is_empty())
			{
				budget_ -= pixels;
				return true;
			}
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
			if (!observations) observations = std::make_shared<Residency>();
			observations->remember({scene.get(), sampling}, {scene, {}, prior ? prior->repairs + 1 : 1}, budget_);
			return false;
		}

		Source resolve(Scene const& scene, Sampling sampling)
		{
			for (auto& known : declared_)
			{
				if (known.source == scene.get() && known.sampling == sampling) return known.value;
			}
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
			Suffix tail{outer, list.ops(), parent};
			while (!tail.later.empty())
			{
				auto const& op = tail.later.front();
				tail.later = tail.later.subspan(1);
				auto* part = std::get_if<Placement>(&op);
				if (!part) continue;
				bool optional = part->opacity == 1 && !part->child->mask();
				bool candidate =
					optional && demand && !dest.program.scene->mask() && LayerPolicy::candidate(*part->child);
				if (optional && !candidate && !LayerPolicy::descend(*part->child)) continue;
				auto position = parent + part->origin;
				auto visible = part->clip ? clip.intersect(part->clip->offset(parent)) : clip;
				auto bounds = part->child->bounds().offset(position);
				auto ink = bounds.intersect(visible);
				if (ink.empty()) continue;
				auto scale = dest.program.view.scale;
				int x = int(std::floor(ink.x * scale)), y = int(std::floor(ink.y * scale));
				int x2 = int(std::ceil(ink.right() * scale)), y2 = int(std::ceil(ink.bottom() * scale));
				if (demand && std::ranges::none_of(demand->boxes(),
								  [&](auto r) { return r.x1 < x2 && r.x2 > x && r.y1 < y2 && r.y2 > y; }))
					continue;
				Sampling sampling{{position.x - x / scale, position.y - y / scale}, {x2 - x, y2 - y}, scale};
				if (optional &&
					(!candidate || bounds.x * scale != x || bounds.y * scale != y || bounds.right() * scale != x2 ||
						bounds.bottom() * scale != y2 || visible.x * scale > x || visible.y * scale > y ||
						visible.right() * scale < x2 || visible.bottom() * scale < y2 ||
						!promote(part->child, sampling, x, y, *demand, tail)))
				{
					if (LayerPolicy::descend(*part->child)) walk(dest, *part->child, position, visible, demand, &tail);
					continue;
				}
				auto input = resolve(part->child, sampling);
				auto it = std::ranges::find(dest.sources, input);
				auto index = std::size_t(it - dest.sources.begin());
				if (it == dest.sources.end()) dest.sources.push_back(input);
				dest.program.bindings.emplace(part, Binding{parent, visible, {x, y}, index});
			}
		}
	};

} // namespace retinue::paint::detail
