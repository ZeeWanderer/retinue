module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:products_p;
import :stamps_p;
import retinue.compute;
import retinue.scene;
import retinue.damage;

namespace retinue::paint::detail
{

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
	struct ProductIndex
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

		void inherit(ProductIndex const& old, std::size_t budget)
		{
			for (auto& record : old.entries) remember(record.key, record.entry, budget);
		}

		bool live() const
		{
			return std::ranges::none_of(entries, [](auto& record) { return record.entry.source.expired(); });
		}
	};
	// Raster products and prediction state advance independently, but are
	// published together by one accepted presentation ticket.
	struct Residency
	{
		std::shared_ptr<ProductIndex const> layers;
		StampHistory stamps;
		StampFeedback demand;

		std::size_t pixels() const
		{
			return (layers ? layers->pixels : 0) + (stamps ? stamps->pixels : 0);
		}
	};
	using Samples = compute::Reads<Sample>;
	using Source = compute::Product<Sample>;

} // namespace retinue::paint::detail
