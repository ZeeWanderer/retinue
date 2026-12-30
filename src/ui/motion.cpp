module;

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

module retinue.layout;

namespace retinue::ui
{

	// Run matching once per retarget, never per tick. No previous layout tree or
	// previous interval is linked into a new interval.
	struct Tracks
	{
		template <class T>
		struct Start
		{
			std::size_t index;
			T from;
		};
		struct Opacity
		{
			std::size_t instruction;
			double from, to;
		};
		struct Child
		{
			std::size_t index;
			std::shared_ptr<Tracks const> flight;
		};
		Animation timing;
		Time start, deadline;
		std::vector<Start<Size>> sizes;
		std::vector<Start<Point>> origins, offsets, shifts;
		std::vector<Start<double>> alpha;
		std::vector<Opacity> opacity;
		std::vector<Child> children;
		std::vector<Exit> exits;

		bool geometry() const
		{
			return !sizes.empty() || !origins.empty() || !offsets.empty() || !shifts.empty();
		}
		std::shared_ptr<Tracks const> nested(std::size_t index) const
		{
			auto it = std::ranges::lower_bound(children, index, {}, &Child::index);
			return it != children.end() && it->index == index ? it->flight : nullptr;
		}
		void attach(std::size_t index, std::shared_ptr<Tracks const> flight)
		{
			if (!flight) return;
			deadline = std::max(deadline, flight->deadline);
			children.push_back({index, std::move(flight)});
		}
	};

	namespace
	{

		Point mix(Point a, Point b, double t)
		{
			return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
		}

		Point position(Metrics const& metrics, std::size_t site, ir::Mount const& range, std::size_t child)
		{
			return range.count == 1 ? metrics.boxes[site].offset : metrics.offsets[child];
		}

		struct KeyHash
		{
			std::size_t operator()(ir::VisualKey const& id) const
			{
				return id.address.hash();
			}
		};

		struct Previous
		{
			std::size_t index;
			bool leaving;
		};

		using Millis = std::chrono::milliseconds;

		// Compare animation endpoints, not freshly recorded ink or input bindings.
		// Matching child slots are sufficient here; each child owns its own clock.
		bool same_target(Placed const& previous, Placed const& to)
		{
			if (previous.children.size() != to.children.size()) return false;
			for (std::size_t i = 0; i < to.children.size(); ++i)
				if (previous.children[i]->program->key != to.children[i]->program->key) return false;
			auto& a = *previous.metrics;
			auto& b = *to.metrics;
			if (&a != &b && (a.offsets != b.offsets || !std::ranges::equal(a.boxes, b.boxes, [](Geometry x, Geometry y)
														   { return x.offset == y.offset && x.size == y.size; })))
				return false;
			auto& before = *previous.program->body;
			auto& after = *to.program->body;
			if (&before == &after) return true;
			for (auto i : after.motion_sites())
			{
				auto op = after[i].op;
				if (auto range = op.get<ir::Mount>(); range && *range != *before[i].op.get<ir::Mount>()) return false;
				if (auto alpha = op.get<ir::Opacity>(); alpha && alpha->value != before[i].op.get<ir::Opacity>()->value)
					return false;
				if (auto shift = op.get<ir::Offset>(); shift && shift->delta != before[i].op.get<ir::Offset>()->delta)
					return false;
			}
			return true;
		}

		using Flight = std::shared_ptr<Tracks const>;

		Flight plan(Placed const& old, Placed const& to, std::optional<Animation> scope, Flight const& playing,
			Placed const& previous, Time now, bool initial = false)
		{
			if ((!initial && &old == &to) || (!scope && !playing && !to.program->has_motion)) return {};
			if (playing && &previous == &to) return now < playing->deadline ? playing : nullptr;
			if (to.program->motion &&
				(initial ? to.program->motion->initial : to.program->motion != old.program->motion))
				scope = *to.program->motion;
			// This body has already projected the transaction's intermediate values.
			// Descendant scopes can still animate independently.
			if (to.program->sampled_layout) scope.reset();
			auto& before = *old.program->body;
			auto& after = *to.program->body;
			if (before.code.data() != after.code.data()) return {};
			// The viewport already samples its scroll gesture. A newly visible row
			// isn't a semantic insertion and must not acquire an entrance animation.
			if (auto port = after[0].op.get<ir::Viewport>())
			{
				auto prior = before[0].op.get<ir::Viewport>();
				if (prior->area->offset != port->area->offset) return {};
			}

			// Rebuilding a sibling (e.g. losing keyboard focus) is not a retarget.
			// Reuse starts and absolute deadlines even on a run of consecutive writes.
			if (playing && !to.program->sampled_layout && same_target(previous, to))
			{
				if (previous.children == to.children) return now < playing->deadline ? playing : nullptr;
				auto next = std::make_shared<Tracks>(*playing);
				next->deadline = next->start + next->timing.duration;
				next->children.clear();
				// A previously idle child can acquire its own animation on this write.
				for (std::size_t j = 0; j < to.children.size(); ++j)
				{
					next->attach(j,
						plan(*old.children[j], *to.children[j], scope, playing->nested(j), *previous.children[j], now));
				}
				return now < next->deadline ? next : nullptr;
			}

			auto tracks = std::make_shared<Tracks>();
			tracks->start = tracks->deadline = now;
			// An in-flight sibling can continue, but it cannot lend its deadline to
			// a new mutation. Only an authored transaction propagates to children.
			tracks->timing = scope.value_or(Animation{Millis::zero()});
			if (!scope && playing && playing->start + playing->timing.duration > now)
				tracks->timing = {
					std::chrono::ceil<Millis>(playing->start + playing->timing.duration - now), playing->timing.curve};
			bool moving = false;
			// Mount origins follow visual keys, not instruction or child order.
			// Mount sizes ride along with motion but do not start a clock by themselves.
			if (old.metrics != to.metrics)
			{
				for (std::size_t i = 0; i < after.size(); ++i)
				{
					auto& a = old.metrics->boxes[i];
					auto& b = to.metrics->boxes[i];
					bool resized = a.size != b.size;
					if (resized) tracks->sizes.push_back({i, a.size});
					if (!resized && a.offset == b.offset) continue;
					if (after.code[i].opcode == ir::kind<ir::Mount>()) continue;
					if (a.offset != b.offset) tracks->origins.push_back({i, a.offset});
					moving = true;
				}
			}
			for (auto i : after.motion_sites())
			{
				auto op = after[i].op;
				if (auto opacity = op.get<ir::Opacity>())
				{
					auto from = old.effects ? old.effects->opacity[i] : before[i].op.get<ir::Opacity>()->value;
					// Effects is indexed by instruction, including stationary opacity scopes.
					tracks->opacity.push_back({i, from, opacity->value});
					moving |= from != opacity->value;
					continue;
				}
				if (auto shift = op.get<ir::Offset>())
				{
					auto start = before[i].op.get<ir::Offset>()->delta;
					auto end = shift->delta;
					if (start != end)
					{
						tracks->shifts.push_back({i, {start.x - end.x, start.y - end.y}});
						moving = true;
					}
					continue;
				}
				auto next = op.get<ir::Mount>();
				auto prior = before[i].op.get<ir::Mount>();
				auto start = [&](std::size_t j, Point origin, double alpha)
				{
					if (origin != position(*to.metrics, i, *next, j))
					{
						if (next->count == 1) tracks->origins.push_back({i, origin});
						else tracks->offsets.push_back({j, origin});
						moving = true;
					}
					if (alpha != 1)
					{
						tracks->alpha.push_back({j, alpha});
						moving = true;
					}
				};
				auto enter = [&](std::size_t j)
				{
					auto& effect = next->transition().insertion;
					start(j, position(*to.metrics, i, *next, j) + effect.offset, effect.fade ? 0 : 1);
				};
				// A new surface has no previous keys. Only explicitly animated
				// boundaries enter; ancestors carry the destination geometry unchanged.
				if (initial)
				{
					for (auto j = next->index; j < next->index + next->count; ++j)
					{
						if (scope) enter(j);
						else
						{
							auto& child = *to.children[j];
							tracks->attach(j, plan(child, child, {}, {}, child, now, true));
						}
					}
					continue;
				}
				auto match = [&](std::size_t j, std::size_t index)
				{
					start(j, position(*old.metrics, i, *prior, index), old.effects ? old.effects->alpha[index] : 1.);
					auto& child = *to.children[j];
					auto nested = plan(*old.children[index], child, scope, playing ? playing->nested(index) : nullptr,
						*previous.children[index], now);
					if (!nested) return;
					auto end = nested->start + nested->timing.duration;
					if (!scope && old.children[index]->size != child.size && end > now + tracks->timing.duration)
						tracks->timing = {std::chrono::ceil<Millis>(end - now), nested->timing.curve};
					tracks->attach(j, std::move(nested));
				};
				// Stable ranges, especially single mounts, need no key table.
				if (prior->count == next->count && (!old.effects || old.effects->exits.empty()))
				{
					std::size_t k = 0;
					while (k < next->count &&
						   old.children[prior->index + k]->program->key == to.children[next->index + k]->program->key)
						++k;
					if (k == next->count)
					{
						for (k = 0; k < next->count; ++k) match(next->index + k, prior->index + k);
						continue;
					}
				}
				std::unordered_map<ir::VisualKey, Previous, KeyHash> slots;
				for (auto j = prior->index; j < prior->index + prior->count; ++j)
					slots.emplace(old.children[j]->program->key, Previous{j, false});
				if (old.effects)
				{
					for (std::size_t j = 0; j < old.effects->exits.size(); ++j)
					{
						auto& item = old.effects->exits[j];
						if (item.instruction == i) slots.emplace(item.key, Previous{j, true});
					}
				}
				for (auto j = next->index; j < next->index + next->count; ++j)
				{
					auto found = slots.find(to.children[j]->program->key);
					if (found == slots.end())
					{
						enter(j);
						continue;
					}
					auto [index, leaving] = found->second;
					slots.erase(found);
					if (leaving)
					{
						auto& exit = old.effects->exits[index];
						start(j, exit.origin, exit.alpha);
					}
					else match(j, index);
				}
				// Preserve painter order, never hash-table iteration order.
				if (old.effects)
				{
					for (auto& exit : old.effects->exits)
						if (exit.instruction == i && slots.contains(exit.key)) tracks->exits.push_back(exit);
				}
				for (auto j = prior->index; j < prior->index + prior->count; ++j)
				{
					auto& child = *old.children[j];
					auto key = child.program->key;
					if (!slots.contains(key)) continue;
					double alpha = old.effects ? old.effects->alpha[j] : 1.;
					if (!alpha || child.ink->bounds().empty()) continue;
					auto origin = position(*old.metrics, i, *prior, j);
					auto const& removal = prior->transition().removal;
					tracks->exits.push_back({i, key, child.ink, origin, origin + removal.offset, alpha, removal.fade});
				}
			}
			// Custom layouts can emit mounts in a different order from their child slots.
			if (!std::ranges::is_sorted(tracks->children, {}, &Tracks::Child::index))
				std::ranges::sort(tracks->children, {}, &Tracks::Child::index);
			// Nested tracks already contributed their own deadlines. A stationary
			// parent must not extend a shorter scoped animation, even on reuse.
			if (!moving && tracks->exits.empty()) tracks->timing.duration = Millis::zero();
			if (tracks->timing.duration > Millis::zero())
				tracks->deadline = std::max(tracks->deadline, now + tracks->timing.duration);
			else tracks->exits.clear();
			if (tracks->deadline <= now) return {};
			return tracks;
		}

		Result<Layout> interpolate(Tracks const& tracks, Placed const& to, Time time)
		{
			auto elapsed = time - tracks.start;
			auto active = elapsed < tracks.timing.duration;
			double t = active ? tracks.timing.progress(elapsed) : 1.;
			auto now = std::make_shared<Placed>();
			now->program = to.program;
			now->fonts = to.fonts;
			now->proposal = to.proposal;
			now->children = to.children;
			if (active && tracks.geometry())
			{
				auto metrics = std::make_shared<Metrics>(*to.metrics);
				for (auto& [i, from] : tracks.sizes)
				{
					auto& size = metrics->boxes[i].size;
					size = {std::lerp(from.width, size.width, t), std::lerp(from.height, size.height, t)};
				}
				for (auto& [i, from] : tracks.origins)
				{
					auto& origin = metrics->boxes[i].offset;
					origin = mix(from, origin, t);
				}
				for (auto& [j, from] : tracks.offsets) metrics->offsets[j] = mix(from, metrics->offsets[j], t);
				// The destination operand already translates both products. Only its
				// residual belongs in the visible box, including on reversal mid-flight.
				for (auto& [i, correction] : tracks.shifts)
				{
					auto& origin = metrics->boxes[i].offset;
					origin = origin + mix(correction, {}, t);
				}
				now->metrics = std::move(metrics);
			}
			else now->metrics = to.metrics;
			now->size = now->metrics->boxes.front().size;

			for (auto& [j, nested] : tracks.children)
			{
				if (time >= nested->deadline) continue;
				auto child = interpolate(*nested, *to.children[j], time);
				if (!child) return std::unexpected(child.error());
				now->children[j] = std::move(*child);
			}
			auto effects = std::make_shared<Effects>();
			effects->alpha.resize(to.children.size(), 1.);
			if (!tracks.opacity.empty()) effects->opacity.resize(to.program->body->size());
			for (auto& [i, from, target] : tracks.opacity)
				effects->opacity[i] = active && from != target ? std::lerp(from, target, t) : target;
			if (active)
			{
				for (auto& [j, from] : tracks.alpha) effects->alpha[j] = std::lerp(from, 1., t);
				effects->exits = tracks.exits;
				for (auto& exit : effects->exits)
				{
					exit.origin = mix(exit.origin, exit.end, t);
					if (exit.fade) exit.alpha *= 1 - t;
				}
			}
			now->effects = std::move(effects);
			if (auto result = record_products(*now, ir::ink | ir::routes); !result)
				return std::unexpected(result.error());
			return now;
		}

	} // namespace

	Result<Presentation> sample(Presentation const& previous, Layout to, Transaction tx)
	{
		if (!to) return fail(Errc::invalid, "animation destination");
		Presentation result{to, to, {}};
		if (tx.reduced_motion) return result;
		bool first = !previous.visible || previous.visible->program->identity != to->program->identity;
		if (!first && previous.destination == to) result.interval = previous.interval;
		else
		{
			auto tracks =
				first ? plan(*to, *to, {}, {}, *to, tx.time, true) :
						plan(*previous.visible, *to, tx.animation,
							previous.interval ? previous.interval->tracks : nullptr, *previous.destination, tx.time);
			if (tracks)
				result.interval =
					Interval{tx.time, std::chrono::ceil<Millis>(tracks->deadline - tx.time), std::move(tracks)};
		}
		if (!result.interval) return result;
		auto& flight = *result.interval;
		if (tx.time >= flight.tracks->deadline)
		{
			result.interval.reset();
			return result;
		}
		auto current = interpolate(*flight.tracks, *to, tx.time);
		if (!current) return std::unexpected(current.error());
		result.visible = std::move(*current);
		return result;
	}

} // namespace retinue::ui
