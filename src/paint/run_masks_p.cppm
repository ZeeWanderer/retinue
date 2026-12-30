module;

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:run_masks_p;
import retinue.scene;

namespace retinue::paint::detail
{
	// Shaping may create independent paragraphs with identical ink. A run is
	// one compositing operation: never split ligatures or overlapping glyphs.
	struct RunSample
	{
		Glyphs const& run;
		Point offset;
		double scale;
		int width, height;

		std::uint64_t hash() const
		{
			auto h = run.font.face().unique_id() * 0xb492b66fbe98f273ULL;
			auto mix = [&](double value)
			{
				h = (h ^ std::bit_cast<std::uint64_t>(value + 0.)) * 0x9e3779b97f4a7c15ULL;
			};
			mix(run.font.size());
			mix(offset.x);
			mix(offset.y);
			for (auto& g : run.glyphs)
			{
				h = (h ^ g.id) * 0x9e3779b97f4a7c15ULL;
				mix(g.position.x);
				mix(g.position.y);
			}
			return h ^ (h >> 32);
		}
	};

	struct RunMask
	{
		std::uint64_t face;
		double size;
		Point offset;
		double scale;
		std::vector<Glyph> glyphs;
		BLImage alpha;

		bool matches(RunSample const& sample) const
		{
			auto& font = sample.run.font;
			return offset == sample.offset && scale == sample.scale && face == font.face().unique_id() &&
			       size == font.size() && alpha.width() == sample.width && alpha.height() == sample.height &&
			       std::ranges::equal(glyphs, sample.run.glyphs,
					   [](Glyph const& a, Glyph const& b) { return a.id == b.id && a.position == b.position; });
		}

		std::size_t cost() const
		{
			return (std::size_t(alpha.width()) * alpha.height() + 3) / 4;
		}
	};

	struct RunDemand
	{
		static constexpr unsigned index_bits = 10;
		static constexpr unsigned slots = 1u << index_bits;
		static constexpr unsigned count_mask = 7;
		using Counts = std::array<std::uint32_t, slots>;
		std::unique_ptr<Counts> counts;
		std::bitset<slots> pins;
		std::array<std::uint16_t, 64> sample{};
		bool sparse{};

		// Only misses need a streak. A hit protects its slot without
		// allocating or populating a table of cold candidates.
		bool observe(unsigned slot, std::uint64_t hash, RunDemand const* previous, unsigned& repeats)
		{
			if (!counts) counts = std::make_unique<Counts>();
			auto tag = std::uint32_t(hash) & ~count_mask;
			auto& entry = (*counts)[slot];
			auto prior = !entry && previous && previous->counts ? (*previous->counts)[slot] : entry;
			unsigned count = (prior & ~count_mask) == tag ? prior & count_mask : 0;
			// A pair that disappears at the next scroll step is common.
			// Count a third use, or the first repeat across presentations.
			if (count >= 2 || (!entry && count)) ++repeats;
			entry = tag | std::min(count + 1, count_mask);
			return count == count_mask;
		}

		bool requested(unsigned slot) const
		{
			return pins[slot] || (counts && (*counts)[slot]);
		}

		// This sketch can restore full probing, never authorize a mask.
		bool sample_miss(unsigned slot, std::uint64_t hash, RunDemand const& previous)
		{
			auto index = slot % sample.size();
			auto tag = std::uint16_t(hash) | 1;
			bool seen = sample[index] == tag || previous.sample[index] == tag;
			sample[index] = tag;
			return seen;
		}
	};

	struct RunProbes
	{
		unsigned probes{}, repeats{}, hits{};

		bool sample_next(RunDemand const* previous) const
		{
			// Give a new working set two accepted frames to demonstrate
			// cross-frame reuse before reducing the sampling rate.
			if (!previous || hits * 8 >= probes || repeats * 4 >= probes) return false;
			return previous->sparse ? probes >= 8 : probes >= 64 && previous->counts;
		}
	};

	struct RunBank
	{
		std::array<std::shared_ptr<RunMask const>, RunDemand::slots> masks;
		std::size_t pixels{};
	};
} // namespace retinue::paint::detail
