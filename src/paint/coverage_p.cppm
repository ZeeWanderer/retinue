module;
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:coverage_p;
import :text_batches_p;
import retinue.scene;
import retinue.compute;

namespace retinue::paint::detail
{
	// Translated origins can differ by a few ulps after device scaling.
	// Resolve them once at 32 fractional bits per pixel, before choosing
	// direct or prepared ink. Never round layout or compare with epsilon.
	inline Point text_position(Point logical, double scale)
	{
		auto device = [scale](double p)
		{
			return std::nearbyint(p * scale * 0x1p32) * 0x1p-32;
		};
		return {device(logical.x), device(logical.y)};
	}

	inline BLResult fill_text(BLContext& ctx, Label const& label, Point pos)
	{
		for (auto& line : label.content->runs)
		{
			if (line.glyphs.empty()) continue;
			// BLGlyphRun is a strided, read-only input, but its C data members are void*.
			BLGlyphRun run{};
			run.glyph_advance = run.placement_advance = sizeof(Glyph);
			run.placement_type = BL_GLYPH_PLACEMENT_TYPE_USER_UNITS;
			for (std::size_t first = 0; first < line.glyphs.size();)
			{
				auto batch = detail::next_batch(line, label.color, first);
				auto* glyphs = const_cast<Glyph*>(batch.glyphs.data());
				run.glyph_data = &glyphs->id;
				run.placement_data = &glyphs->position;
				run.size = batch.glyphs.size();
				if (batch.color.argb >> 24)
					BL_PROPAGATE(ctx.fill_glyph_run(BLPoint(pos.x, pos.y), line.font, run, BLRgba32(batch.color.argb)));
				first += run.size;
			}
		}
		return BL_SUCCESS;
	}

	inline BLResult draw(BLContext& ctx, Label const& label, Point origin, Rect clip, double scale)
	{
		auto pos = origin + label.origin;
		if (label.content->ink.offset(pos).intersect(clip).empty()) return BL_SUCCESS;
		auto at = text_position(pos, scale);
		return fill_text(ctx, label, {at.x / scale, at.y / scale});
	}

	struct Coverage
	{
		struct Item
		{
			Point position;
			BLImage alpha;
		};
		// Keys belong to this exact immutable scene. A different placement
		// of the same shared label is not the same sampling operation.
		std::weak_ptr<List const> scene;
		std::unordered_map<Label const*, Item> masks;
		std::size_t bytes{};

		// There is one possible successor per version. The event owner
		// admits it, one worker publishes it, and an already issued pass
		// never reads it. Completion can outlive the originating ticket.
		struct Successor
		{
			enum Phase : std::uint8_t
			{
				available,
				running,
				yielding,
				deferred,
				complete,
				failed
			};
			std::atomic<Phase> phase{available};
			std::shared_ptr<Coverage const> built;
			std::atomic_size_t reserved{};

			// Only the idle owner admits jobs and counts accepted opportunities.
			// Do not even collect another batch during backoff.
			unsigned skipped{}, delay{1};
			bool admit(std::size_t bytes)
			{
				auto state = phase.load(std::memory_order_acquire);
				if (state == deferred)
				{
					if (++skipped == delay)
					{
						skipped = 0;
						delay = std::min(delay * 2, 8u);
						phase.store(available, std::memory_order_release);
					}
					return false;
				}
				if (state != available || !bytes) return false;
				reserved = bytes;
				phase.store(running, std::memory_order_release);
				return true;
			}

			void withdraw()
			{
				// Completion wins even when the next frame took an older snapshot.
				auto expected = running;
				if (phase.load(std::memory_order_relaxed) == running)
					phase.compare_exchange_strong(expected, yielding, std::memory_order_relaxed);
			}

			void abandon(Phase outcome)
			{
				reserved = 0;
				phase.store(outcome, std::memory_order_release);
			}
		};
		mutable Successor next;
	};

	struct Preparation
	{
		struct Request
		{
			Label const* label;
			Point position;
			int x, y, width, height;
		};
		std::shared_ptr<Coverage const> previous;
		std::vector<Request> requests;
		double scale{};
		std::size_t requested{};
		bool offered{};

		std::shared_ptr<Coverage const> ready() const
		{
			auto const& slot = previous->next;
			return slot.phase.load(std::memory_order_acquire) == Coverage::Successor::complete ? slot.built : previous;
		}

		// Called on a single compute lane, without a surface, host backing or
		// lease. The next required frame can withdraw slack between labels.
		void build(compute::Team& team)
		{
			using Slot = Coverage::Successor;
			auto& slot = previous->next;
			auto interrupted = [&]
			{
				return slot.phase.load(std::memory_order_relaxed) == Slot::yielding;
			};
			if (interrupted()) return slot.abandon(Slot::deferred);
			auto owner = previous->scene.lock();
			if (!owner || team.cancelled()) return slot.abandon(Slot::failed);
			auto next = std::make_shared<Coverage>();
			next->scene = owner;
			next->masks = previous->masks;
			next->bytes = previous->bytes;
			for (auto const& job : requests)
			{
				if (interrupted())
				{
					if (next->bytes == previous->bytes) return slot.abandon(Slot::deferred);
					break;
				}
				if (team.cancelled()) break;
				BLImage mask;
				BLContext target;
				auto at = text_position(job.position, scale);
				Label label{job.label->content, {}, 0xffffffff};
				if (mask.create(job.width, job.height, BL_FORMAT_A8) != BL_SUCCESS ||
					target.begin(mask) != BL_SUCCESS || target.clear_all() != BL_SUCCESS ||
					target.scale(scale) != BL_SUCCESS ||
					fill_text(target, label, {(at.x - job.x) / scale, (at.y - job.y) / scale}) != BL_SUCCESS ||
					target.end() != BL_SUCCESS)
					break;
				next->bytes += std::size_t(job.width) * job.height;
				next->masks.emplace(job.label, Coverage::Item{job.position, std::move(mask)});
			}
			if (next->bytes == previous->bytes) return slot.abandon(Slot::failed);
			slot.built = std::move(next);
			slot.phase.store(Slot::complete, std::memory_order_release);
		}
	};

	// A change of scene or backing epoch ends this run of evidence. Never
	// populate a global paragraph cache with transient scroll phases.
	class CoverageTrial
	{
		std::shared_ptr<Preparation> next_;
		std::size_t available_{}, glyphs_{};
		bool training_{};

	public:
		CoverageTrial(Scene const& scene, std::shared_ptr<Coverage const> prior, double scale, std::size_t limit)
		{
			next_ = std::make_shared<Preparation>();
			next_->scale = scale;
			if (prior && prior->scene.lock() == scene)
			{
				next_->previous = std::move(prior);
				training_ = true;
			}
			else
			{
				auto initial = std::make_shared<Coverage>();
				initial->scene = scene;
				next_->previous = std::move(initial);
			}
			available_ = std::min<std::size_t>(limit / 4, 512 * 1024);
		}

		BLResult label(BLContext& ctx, Label const& label, Point origin, Rect clip)
		{
			auto fallback = [&]
			{
				return draw(ctx, label, origin, clip, next_->scale);
			};
			if (!training_ || !label.color.uniform() || label.color.argb >> 24 != 255 ||
				label.content->runs.size() != 1)
				return fallback();
			auto count = label.content->runs.front().glyphs.size();
			if (count < 5 || count > 64) return fallback();
			auto pos = origin + label.origin;
			auto ink = label.content->ink.offset(pos);
			auto scale = next_->scale;
			if (ink.intersect(clip).empty()) return BL_SUCCESS;
			if (ink.width * scale > 1024 || ink.height * scale > 128) return fallback();
			int x = int(std::floor(ink.x * scale)), y = int(std::floor(ink.y * scale));
			int right = int(std::ceil(ink.right() * scale)), bottom = int(std::ceil(ink.bottom() * scale));
			if (clip.x * scale > x || clip.y * scale > y || clip.right() * scale < right ||
				clip.bottom() * scale < bottom)
				return fallback();
			auto const& bank = *next_->previous;
			if (auto it = bank.masks.find(&label); it != bank.masks.end())
			{
				if (it->second.position != pos) return fallback();
				BL_PROPAGATE(ctx.save());
				BL_PROPAGATE(ctx.reset_transform());
				BL_PROPAGATE(ctx.fill_mask(BLPointI{x, y}, it->second.alpha, BLRgba32(label.color.argb)));
				return ctx.restore();
			}
			if (bank.next.phase.load(std::memory_order_relaxed) != Coverage::Successor::available) return fallback();
			auto area = std::size_t(right - x) * (bottom - y);
			auto& jobs = next_->requests;
			if (area && area <= count * 1024 && bank.bytes + next_->requested + area <= available_ &&
				bank.masks.size() + jobs.size() < 256 && jobs.size() < 8 && glyphs_ + count <= 96 &&
				std::ranges::none_of(jobs, [&](auto const& job) { return job.label == &label; }))
			{
				jobs.push_back({&label, pos, x, y, right - x, bottom - y});
				next_->requested += area;
				glyphs_ += count;
			}
			return fallback();
		}

		std::shared_ptr<Preparation> finish(std::size_t free_bytes) &&
		{
			if (next_->previous->bytes + next_->previous->next.reserved > free_bytes) return {};
			if (next_->previous->bytes + next_->requested > free_bytes) next_->requests.clear();
			return std::move(next_);
		}
	};
} // namespace retinue::paint::detail
