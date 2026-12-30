module;

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <blend2d/blend2d.h>

module retinue.raster:stamps_p;
import retinue.scene;
import :run_masks_p;
import :coverage_p;

namespace retinue::paint::detail
{
	// A stamp describes one source-over operation, never a flattened group.
	// Matching by value permits reuse between otherwise unrelated lists.
	struct StampKey
	{
		// x and y are local device phase units. Width and height remain
		// logical: every bank already belongs to one output scale.
		static constexpr double phase_units = 0x1p24;
		Rect rect;
		Color color;
		double radius, stroke, blur, spread;
		std::uint64_t asset{};

		Rect placement(double scale) const
		{
			auto precision = scale * phase_units;
			return {rect.x / precision, rect.y / precision, rect.width, rect.height};
		}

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
		static constexpr unsigned probe_limit = 8;
		static_assert(std::has_single_bit(slots) && probe_limit <= slots);
		std::array<std::shared_ptr<PrimitiveStamp const>, slots> images;
		std::shared_ptr<RunBank const> runs;
		std::size_t pixels{};

		// Search beyond a collision only after reuse from an accepted frame.
		// Before replacing a primary entry we still have to check for an
		// existing copy, even if it is the first key drawn in this frame.
		std::size_t alternative(std::uint64_t hash, StampKey const& key, bool allow_new) const
		{
			auto primary = hash % slots;
			// The bank never removes individual entries. An odd stride
			// visits distinct slots and the first vacancy ends the search.
			auto stride = (hash >> 48) | 1;
			for (unsigned i = 1; i < probe_limit; ++i)
			{
				auto slot = (primary + i * stride) % slots;
				auto const& other = images[slot];
				if (!other) return allow_new ? slot : primary;
				if (other->key == key) return slot;
			}
			return primary;
		}
	};

	using StampHistory = std::shared_ptr<StampBank const>;

	// One frame of hints, not a cache of images. A site may move between
	// device phases; actual reads must still match the full StampKey.
	struct StampDemand
	{
		enum Signal : std::uint32_t
		{
			unknown,
			missed,
			probation,
			likely
		};
		static constexpr std::uint32_t signal_mask = 3;
		static constexpr unsigned index_bits = 9;
		std::array<std::uint32_t, 1u << index_bits> sites{};

		static std::uint32_t signature(DrawSite site, StampKey key)
		{
			key.rect.x = key.rect.y = 0;
			auto h = key.hash() ^ (site.token * 0x9e3779b97f4a7c15ULL);
			return std::uint32_t(h >> 32) & ~signal_mask;
		}
		Signal lookup(std::uint32_t id) const
		{
			auto entry = sites[id >> (32 - index_bits)];
			return (entry & ~signal_mask) == id ? Signal(entry & signal_mask) : unknown;
		}
		void record(std::uint32_t id, Signal signal)
		{
			auto& entry = sites[id >> (32 - index_bits)];
			// A provisional miss must not displace an actual repeat.
			if (signal != missed || !entry) entry = id | signal;
		}
	};

	struct StampFeedback
	{
		std::unique_ptr<StampDemand> sites;
		RunDemand runs;

		bool empty() const
		{
			return !sites && !runs.counts && !runs.sparse && runs.pins.none();
		}

		bool unchanged(StampFeedback const& previous) const
		{
			return !sites && !previous.sites && !runs.counts && !previous.runs.counts &&
			       runs.sparse == previous.runs.sparse && runs.pins == previous.runs.pins &&
			       (!runs.sparse || runs.sample == previous.runs.sample);
		}
	};

	bool draw_stamp(BLImage& image, Rect local, double scale, Color ink, auto const& render)
	{
		BLContext target;
		return target.begin(image) == BL_SUCCESS && target.clear_all() == BL_SUCCESS &&
		       target.scale(scale) == BL_SUCCESS && render(target, local, ink) == BL_SUCCESS &&
		       target.end() == BL_SUCCESS;
	}

	// Store the small scene reference separately from placement. Only a cold
	// admission needs to erase the operation type or copy its operands.
	struct FrameStamp
	{
		std::optional<StampKey> key;
		BLImage source;
		Rect local;
		double scale;
		std::move_only_function<BLResult(BLContext&, Rect, Color) const> render;
		bool failed{};

		void prepare() noexcept
		{
			// The queue pins source. Draw through a private view so beginning
			// the context cannot detach the queued pixels via copy-on-write.
			BLImageData data;
			source.get_data(&data);
			BLImage target;
			if (target.create_from_data_mut(
					source.width(), source.height(), source.format(), data.pixel_data, data.stride) == BL_SUCCESS &&
				draw_stamp(target, local, scale, key ? key->color : Color{0xffffffff}, render))
				return;
			// Finish the hosted batch even on failure. No lane may read
			// uninitialized pixels, and the output will reject this frame.
			std::memset(data.pixel_data, 0, std::size_t(data.stride) * source.height());
			failed = true;
		}
	};

	// A single encoder owns this trial. Older candidates keep reading their
	// accepted bank; publication exchanges only the successful candidate.
	class StampTrial
	{
		static constexpr unsigned replace_after = 4;
		static constexpr unsigned initial_builds = 4;
		static constexpr unsigned max_builds = 48;
		static constexpr std::size_t max_pixels = 1024 * 1024;
		static constexpr unsigned max_frame_stamps = 192;
		struct Demand
		{
			std::uint32_t tag{};
			std::uint16_t count{}, frame_stamp{};
			unsigned repair{};
			DrawSite first{};
		};
		std::array<Demand, StampBank::slots> demand_{};
		StampHistory prior_;
		StampDemand const* previous_;
		RunDemand const* previous_runs_;
		StampFeedback feedback_;
		RunProbes probes_;
		std::shared_ptr<StampBank> next_;
		std::shared_ptr<RunBank> runs_;
		unsigned run_builds_{}, ordinal_{};
		bool sparse_{};
		bool trimmed_{};
		bool reused_{};
		std::size_t available_, budget_, frame_budget_;
		std::vector<FrameStamp> frame_;
		std::size_t prepared_{}, frame_pixels_{};
		unsigned builds_{}, hits_{}, repair_{};

		void edit_bank()
		{
			if (!next_) next_ = prior_ ? std::make_shared<StampBank>(*prior_) : std::make_shared<StampBank>();
		}

		BLImage const* run_mask(RunSample const& sample, Label const& label)
		{
			auto hash = sample.hash();
			auto slot = unsigned(hash >> (64 - RunDemand::index_bits));
			auto bank = next_ ? next_.get() : prior_.get();
			auto old = bank && bank->runs ? bank->runs->masks[slot].get() : nullptr;
			auto& demand = feedback_.runs;
			++probes_.probes;
			if (old && old->matches(sample))
			{
				demand.pins.set(slot);
				++probes_.hits;
				return &old->alpha;
			}
			if (sparse_)
			{
				if (demand.sample_miss(slot, hash, *previous_runs_)) ++probes_.repeats;
				return nullptr;
			}
			if (!demand.observe(slot, hash, previous_runs_, probes_.repeats) || frame_.size() >= max_frame_stamps ||
				run_builds_ >= max_builds || run_builds_ >= initial_builds + probes_.hits / 4)
				return nullptr;
			if (old && (demand.pins[slot] || (previous_runs_ && previous_runs_->pins[slot]))) return nullptr;

			auto cost = (std::size_t(sample.width) * sample.height + 3) / 4;
			auto cap = std::min<std::size_t>(budget_ / 2, 128 * 1024);
			if (cost > cap) return nullptr;
			edit_bank();
			if (!runs_)
			{
				runs_ = next_->runs ? std::make_shared<RunBank>(*next_->runs) : std::make_shared<RunBank>();
				next_->runs = runs_;
			}
			auto extra = cost - std::min(cost, old ? old->cost() : 0);
			// Only scan on pressure, once. Never evict a recently requested
			// mask to make room for a new scrolling phase.
			if (!trimmed_ && (runs_->pixels + extra > cap || next_->pixels + extra > budget_))
			{
				trimmed_ = true;
				for (unsigned i = 0; i < RunDemand::slots; ++i)
				{
					auto& mask = runs_->masks[i];
					if (!mask || demand.requested(i) || (previous_runs_ && previous_runs_->requested(i))) continue;
					runs_->pixels -= mask->cost();
					next_->pixels -= mask->cost();
					mask.reset();
				}
			}
			if (runs_->pixels + extra > cap || next_->pixels + extra > budget_ ||
				next_->pixels + extra + frame_pixels_ > available_)
				return nullptr;
			BLImage alpha;
			if (alpha.create(sample.width, sample.height, BL_FORMAT_A8) != BL_SUCCESS) return nullptr;
			// The current consumer pays for preparation. Use the existing
			// source-write join, not a second synchronous raster pass here.
			auto at = sample.offset;
			frame_.emplace_back(std::nullopt, alpha, Rect{at.x / sample.scale, at.y / sample.scale, 0, 0}, sample.scale,
				[&label](BLContext& target, Rect box, Color color)
				{ return fill_text(target, {label.content, {}, color}, {box.x, box.y}); });
			++run_builds_;
			demand.pins.set(slot);
			auto replaced = old ? old->cost() : 0;
			next_->pixels = next_->pixels - replaced + cost;
			runs_->pixels = runs_->pixels - replaced + cost;
			auto& stored = runs_->masks[slot];
			stored = std::make_shared<RunMask>(sample.run.font.face().unique_id(), sample.run.font.size(),
				sample.offset, sample.scale, sample.run.glyphs, std::move(alpha));
			return &stored->alpha;
		}

		void record(std::uint32_t id, StampDemand::Signal signal)
		{
			if (!feedback_.sites) feedback_.sites = std::make_unique<StampDemand>();
			feedback_.sites->record(id, signal);
		}

		void confirm(Demand& demand, StampKey const& key)
		{
			auto first = std::exchange(demand.first, {});
			if (!first.token) return;
			auto id = StampDemand::signature(first, key);
			auto recovering = previous_ && previous_->lookup(id) == StampDemand::missed;
			record(id, recovering ? StampDemand::probation : StampDemand::likely);
		}

		BLImage const* prepare_once(Demand& demand, StampKey const& key, int width, int height, std::size_t resident,
			double scale, auto const& render)
		{
			auto area = key.cost(width, height);
			if (frame_.size() >= max_frame_stamps || frame_pixels_ + area > frame_budget_ ||
				resident + frame_pixels_ + area > available_)
				return nullptr;
			BLImage source;
			if (source.create(width, height, key.coverage() ? BL_FORMAT_A8 : BL_FORMAT_PRGB32) != BL_SUCCESS)
				return nullptr;
			frame_.emplace_back(key, std::move(source), key.placement(scale), scale, render);
			frame_pixels_ += area;
			demand.frame_stamp = static_cast<std::uint16_t>(frame_.size());
			return &frame_.back().source;
		}

	public:
		StampTrial(StampHistory prior, StampFeedback const* previous, std::size_t limit, std::size_t dependencies,
			bool parallel)
			: previous_(previous ? previous->sites.get() : nullptr),
			  previous_runs_(previous ? &previous->runs : nullptr), available_(limit - std::min(limit, dependencies)),
			  budget_(std::min({max_pixels, limit / 4, available_})),
			  frame_budget_(parallel ? std::min(budget_, max_pixels / 4) : 0)
		{
			if (prior && prior->pixels <= budget_) prior_ = std::move(prior);
			sparse_ = previous_runs_ && previous_runs_->sparse;
		}
		std::span<FrameStamp> take_pending()
		{
			return std::span(frame_).subspan(std::exchange(prepared_, frame_.size()));
		}
		bool failed() const
		{
			return std::ranges::any_of(frame_, &FrameStamp::failed);
		}
		// A single operation can be replayed under several repair scissors.
		// Only count repeated consumers within a scissor for cold admission.
		void begin_repair()
		{
			++repair_;
		}

		BLResult label(BLContext& ctx, Label const& label, Point origin, Rect clip, double scale)
		{
			auto fallback = [&]
			{
				return draw(ctx, label, origin, clip, scale);
			};
			if (!frame_budget_ || (sparse_ && ordinal_++ % 8 != 0) || !label.color.uniform() ||
				label.color.argb >> 24 != 255 || label.content->runs.size() != 1)
				return fallback();
			auto& run = label.content->runs.front();
			auto pos = origin + label.origin;
			auto box = label.content->ink.offset(pos);
			if (box.intersect(clip).empty()) return BL_SUCCESS;
			if (run.glyphs.empty() || run.glyphs.size() > 32 || !run.font.variation_settings().is_empty() ||
				!run.font.face().unique_id())
				return fallback();
			auto x = std::floor(box.x * scale), y = std::floor(box.y * scale);
			auto right = std::ceil(box.right() * scale), bottom = std::ceil(box.bottom() * scale);
			if (x < clip.x * scale || y < clip.y * scale || right > clip.right() * scale ||
				bottom > clip.bottom() * scale || right <= x || bottom <= y || right - x > 384 || bottom - y > 96)
				return fallback();
			auto at = text_position(pos, scale);
			auto mask = run_mask({run, {at.x - x, at.y - y}, scale, int(right - x), int(bottom - y)}, label);
			if (!mask) return fill_text(ctx, label, {at.x / scale, at.y / scale});
			if (scale != 1)
			{
				BL_PROPAGATE(ctx.save());
				BL_PROPAGATE(ctx.reset_transform());
			}
			BL_PROPAGATE(ctx.fill_mask(BLPointI{int(x), int(y)}, *mask, BLRgba32(label.color.argb)));
			return scale == 1 ? BL_SUCCESS : ctx.restore();
		}

		StampHistory finish() &&
		{
			if (next_) return std::move(next_);
			return std::move(prior_);
		}
		StampFeedback feedback()
		{
			feedback_.runs.sparse = probes_.sample_next(previous_runs_);
			if (feedback_.runs.sparse) feedback_.runs.counts.reset();
			return std::move(feedback_);
		}

		BLImage const* sample(
			StampKey const& key, DrawSite site, int width, int height, bool symbol, double scale, auto const& render)
		{
			auto hash = key.hash();
			auto slot = hash % StampBank::slots;
			auto* bank = next_ ? next_.get() : prior_.get();
			auto* old = bank ? bank->images[slot].get() : nullptr;
			// Cold phase churn can touch hundreds of shapes but reuse almost
			// none. Let actual blits earn more builds within the same frame.
			bool cold = builds_ >= max_builds || (builds_ >= initial_builds && hits_ < builds_ * 4);

			if (old && (reused_ || (!cold && demand_[slot].count == replace_after - 1)) && old->key != key)
			{
				slot = bank->alternative(hash, key, reused_);
				old = bank->images[slot].get();
			}
			auto& demand = demand_[slot];
			if (old && old->key == key && old->pixels.width() == width && old->pixels.height() == height)
			{
				if (demand.repair == repair_) ++hits_;
				if (!reused_ && prior_ && prior_->images[slot].get() == old) reused_ = true;
				demand = {0, 0, 0, repair_};
				return &old->pixels;
			}
			if (cold && !frame_budget_) return nullptr;
			auto tag = std::uint32_t(hash >> 32);
			if (demand.frame_stamp)
			{
				auto& stamp = frame_[demand.frame_stamp - 1];
				if (stamp.key == key && stamp.source.width() == width && stamp.source.height() == height)
				{
					if (demand.repair == repair_ && demand.first.token)
					{
						// Renew only on an actual second use that still needs a
						// temporary. A warm pair can earn residency next frame.
						if (cold) confirm(demand, key);
						else demand.first = {};
					}
					return &stamp.source;
				}
			}
			if (demand.tag != tag || demand.repair != repair_) demand = {tag, 0, 0, repair_};
			if (demand.count >= replace_after) return nullptr;
			++demand.count;
			if (demand.count == 1)
			{
				demand.first = site;
				// The resident allowance may run out between this draw and
				// its next consumer. Never preempt an immediate symbol build
				// or borrow space reserved for the resident bank.
				if (previous_ && site.token && frame_budget_ && (cold || old || !symbol) &&
					frame_budget_ + budget_ <= available_)
				{
					auto id = StampDemand::signature(site, key);
					auto signal = previous_->lookup(id);
					// Assume a miss until a real second draw confirms it. On
					// probation, observe the pair without paying for a guess.
					if (signal == StampDemand::probation) record(id, StampDemand::missed);
					if (signal == StampDemand::likely)
					{
						auto source = prepare_once(demand, key, width, height, bank ? bank->pixels : 0, scale, render);
						if (source) record(id, StampDemand::missed);
						return source;
					}
				}
			}
			// Repetition here pays for one preparation, not for displacing
			// an accepted sample. Never count these draws as resident hits.
			if (cold)
			{
				if (demand.count != 2) return nullptr;
				auto source = prepare_once(demand, key, width, height, bank ? bank->pixels : 0, scale, render);
				if (source) confirm(demand, key);
				return source;
			}
			// A toolbar symbol often appears just once per frame. Admit it to
			// an empty slot, but never evict a stable size for one zoom step.
			if (demand.count != (old ? replace_after : symbol ? 1u : 2u)) return nullptr;
			auto used = (bank ? bank->pixels : 0) - (old ? old->area() : 0);
			auto area = key.cost(width, height);
			if (used + area > budget_ || used + area + frame_pixels_ > available_) return nullptr;
			++builds_;
			BLImage image;
			if (image.create(width, height, key.coverage() ? BL_FORMAT_A8 : BL_FORMAT_PRGB32) != BL_SUCCESS ||
				!draw_stamp(image, key.placement(scale), scale, key.color, render))
				return nullptr;
			edit_bank();
			next_->pixels = used + area;
			auto& result = next_->images[slot];
			result = std::make_shared<PrimitiveStamp>(key, std::move(image));
			return &result->pixels;
		}
	};
} // namespace retinue::paint::detail
