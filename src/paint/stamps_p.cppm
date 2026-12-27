module;

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <utility>
#include <blend2d/blend2d.h>

module retinue.raster:stamps_p;
import retinue.scene;

namespace retinue::paint::detail
{
	// A stamp describes one source-over operation, never a flattened group.
	// Matching by value permits reuse between otherwise unrelated lists.
	struct StampKey
	{
		Rect rect;
		Color color;
		double radius, stroke, blur, spread;
		std::uint64_t asset{};

		bool coverage() const
		{
			return !asset && blur == 0 && (color.argb >> 24) == 255;
		}
		std::size_t cost(int width, int height) const
		{
			// Account in the same four-byte units as layer products.
			auto area = std::size_t(width) * height;
			return coverage() ? (area + 3) / 4 : area;
		}
		bool operator==(StampKey const&) const = default;
		std::uint64_t hash() const
		{
			std::uint64_t hash = asset ^ color.argb;
			for (double value : {rect.x, rect.y, rect.width, rect.height, radius, stroke, blur, spread})
				hash = (hash ^ std::bit_cast<std::uint64_t>(value + 0.)) * 0x9e3779b97f4a7c15ULL;
			return std::rotr(hash, 54);
		}
	};

	struct PrimitiveStamp
	{
		StampKey key;
		BLImage pixels;
		std::size_t area() const
		{
			return key.cost(pixels.width(), pixels.height());
		}
	};

	struct StampBank
	{
		static constexpr unsigned slots = 1024;
		std::array<std::shared_ptr<PrimitiveStamp const>, slots> images;
		std::size_t pixels{};
	};

	using StampHistory = std::shared_ptr<StampBank const>;

	// A single encoder owns this trial. Older candidates keep reading their
	// accepted bank; publication exchanges only the successful candidate.
	class StampTrial
	{
		static constexpr unsigned initial_builds = 4;
		static constexpr unsigned max_builds = 48;
		static constexpr std::size_t max_pixels = 1024 * 1024;
		struct Demand
		{
			std::uint32_t tag{};
			unsigned count{};
		};
		std::array<Demand, StampBank::slots> demand_{};
		StampHistory prior_;
		std::shared_ptr<StampBank> next_;
		std::size_t budget_;
		unsigned builds_{}, hits_{};

	public:
		StampTrial(StampHistory prior, std::size_t limit, std::size_t dependencies)
			: budget_(std::min({max_pixels, limit / 4, limit - std::min(limit, dependencies)}))
		{
			if (prior && prior->pixels <= budget_) prior_ = std::move(prior);
		}
		StampHistory finish() &&
		{
			if (next_) return std::move(next_);
			return std::move(prior_);
		}

		BLImage const* sample(StampKey key, int width, int height, bool symbol, auto render)
		{
			auto hash = key.hash();
			auto slot = hash % StampBank::slots;
			auto* bank = next_ ? next_.get() : prior_.get();
			auto* old = bank ? bank->images[slot].get() : nullptr;
			auto& demand = demand_[slot];
			if (old && old->key == key && old->pixels.width() == width && old->pixels.height() == height)
			{
				demand.count = 0;
				++hits_;
				return &old->pixels;
			}
			// Cold phase churn can touch hundreds of shapes but reuse almost
			// none. Let actual blits earn more builds within the same frame.
			if (builds_ >= max_builds || (builds_ >= initial_builds && hits_ < builds_ * 4)) return nullptr;
			auto tag = std::uint32_t(hash >> 32);
			if (demand.tag != tag) demand = {tag, 0};
			// A toolbar symbol often appears just once per frame. Admit it to
			// an empty slot, but never evict a stable size for one zoom step.
			if (++demand.count != (old ? 4u : symbol ? 1u : 2u)) return nullptr;
			auto used = (bank ? bank->pixels : 0) - (old ? old->area() : 0);
			auto area = key.cost(width, height);
			if (used + area > budget_) return nullptr;
			++builds_;
			BLImage image;
			if (image.create(width, height, key.coverage() ? BL_FORMAT_A8 : BL_FORMAT_PRGB32) != BL_SUCCESS ||
				!render(image))
				return nullptr;
			if (!next_) next_ = prior_ ? std::make_shared<StampBank>(*prior_) : std::make_shared<StampBank>();
			next_->pixels = used + area;
			auto& result = next_->images[slot];
			result = std::make_shared<PrimitiveStamp>(key, std::move(image));
			return &result->pixels;
		}
	};
} // namespace retinue::paint::detail
