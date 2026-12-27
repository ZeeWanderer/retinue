module;

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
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
		struct Start
		{
			Point origin;
			double alpha;
			std::shared_ptr<Tracks const> nested;
		};
		Animation timing;
		Time start, deadline;
		std::shared_ptr<Metrics const> from;
		std::vector<Start> live;
		std::vector<Exit> exits;
		std::vector<double> opacity;
		struct Shift
		{
			std::size_t instruction;
			Point correction;
		};
		std::vector<Shift> shifts;
	};

	namespace
	{

		Point mix(Point a, Point b, double t)
		{
			return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
		}

		template <class M>
		auto& position(M& metrics, std::size_t site, ir::Mount range, std::size_t child)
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
			for (std::size_t i = 0; i < after.size(); ++i)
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
				auto next = std::make_shared<Tracks>(*playing);
				next->deadline = next->start + next->timing.duration;
				for (std::size_t j = 0; j < next->live.size(); ++j)
				{
					auto& child = next->live[j].nested;
					child = plan(*old.children[j], *to.children[j], scope, child, *previous.children[j], now);
					if (child) next->deadline = std::max(next->deadline, child->deadline);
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
			tracks->from = old.metrics;
			tracks->live.resize(to.children.size());
			bool moving = false;
			for (std::size_t i = 0; i < after.size(); ++i)
			{
				if (auto opacity = after[i].op.get<ir::Opacity>())
				{
					if (tracks->opacity.empty()) tracks->opacity.resize(after.size());
					auto from = old.effects ? old.effects->opacity[i] : before[i].op.get<ir::Opacity>()->value;
					tracks->opacity[i] = from;
					moving |= from != opacity->value;
				}
				if (auto shift = after[i].op.get<ir::Offset>())
				{
					auto start = before[i].op.get<ir::Offset>()->delta;
					auto end = shift->delta;
					if (start != end)
					{
						tracks->shifts.push_back({i, {start.x - end.x, start.y - end.y}});
						moving = true;
					}
				}
				auto next = after[i].op.get<ir::Mount>();
				if (!next)
				{
					auto& a = old.metrics->boxes[i];
					auto& b = to.metrics->boxes[i];
					moving |= a.size != b.size || a.offset != b.offset;
					continue;
				}
				auto prior = before[i].op.get<ir::Mount>();
				auto const& insertion = next->transition.insertion;
				// A new surface has no previous keys. Only explicitly animated
				// boundaries enter; ancestors carry the destination geometry unchanged.
				if (initial)
				{
					for (auto j = next->index; j < next->index + next->count; ++j)
					{
						auto& start = tracks->live[j];
						start.origin = position(*to.metrics, i, *next, j);
						start.alpha = 1;
						if (scope)
						{
							start.origin = start.origin + insertion.offset;
							start.alpha = insertion.fade ? 0 : 1;
							moving |= start.alpha != 1 || insertion.offset != Point{};
						}
						else
						{
							auto& child = *to.children[j];
							start.nested = plan(child, child, {}, {}, child, now, true);
							if (start.nested) tracks->deadline = std::max(tracks->deadline, start.nested->deadline);
						}
					}
					continue;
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
					auto& start = tracks->live[j];
					auto target = position(*to.metrics, i, *next, j);
					auto& child = *to.children[j];
					auto match = slots.find(child.program->key);
					if (match == slots.end())
					{
						start.origin = target + insertion.offset;
						start.alpha = insertion.fade ? 0 : 1;
					}
					else
					{
						auto [index, leaving] = match->second;
						slots.erase(match);
						if (leaving)
						{
							auto& exit = old.effects->exits[index];
							start.origin = exit.origin;
							start.alpha = exit.alpha;
						}
						else
						{
							start.origin = position(*old.metrics, i, *prior, index);
							start.alpha = old.effects ? old.effects->alpha[index] : 1;
							auto active = playing ? playing->live[index].nested : nullptr;
							start.nested =
								plan(*old.children[index], child, scope, active, *previous.children[index], now);
							if (start.nested)
							{
								tracks->deadline = std::max(tracks->deadline, start.nested->deadline);
								auto end = start.nested->start + start.nested->timing.duration;
								if (!scope && old.children[index]->size != child.size &&
									end > now + tracks->timing.duration)
									tracks->timing = {std::chrono::ceil<Millis>(end - now), start.nested->timing.curve};
							}
						}
					}
					moving |= start.origin != target || start.alpha != 1 || bool(start.nested);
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
					auto const& removal = prior->transition.removal;
					tracks->exits.push_back({i, key, child.ink, origin, origin + removal.offset, alpha, removal.fade});
				}
			}
			if (tracks->timing.duration > Millis::zero() && (moving || !tracks->exits.empty()))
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
			auto metrics = std::make_shared<Metrics>(*to.metrics);
			auto effects = std::make_shared<Effects>();
			effects->alpha.resize(to.children.size());
			effects->opacity.resize(tracks.opacity.size());
			auto& body = *to.program->body;
			for (std::size_t i = 0; i < body.size(); ++i)
			{
				auto& a = tracks.from->boxes[i];
				auto& b = metrics->boxes[i];
				b.size = {std::lerp(a.size.width, b.size.width, t), std::lerp(a.size.height, b.size.height, t)};
				if (auto alpha = body[i].op.get<ir::Opacity>())
					effects->opacity[i] = std::lerp(tracks.opacity[i], alpha->value, t);
				auto range = body[i].op.get<ir::Mount>();
				if (!range)
				{
					b.offset = mix(a.offset, b.offset, t);
					continue;
				}
				for (auto j = range->index; j < range->index + range->count; ++j)
				{
					auto& start = tracks.live[j];
					auto& origin = position(*metrics, i, *range, j);
					origin = mix(start.origin, origin, t);
					effects->alpha[j] = std::lerp(start.alpha, 1., t);
					if (start.nested && time < start.nested->deadline)
					{
						auto child = interpolate(*start.nested, *to.children[j], time);
						if (!child) return std::unexpected(child.error());
						now->children[j] = std::move(*child);
					}
				}
			}
			// The destination operand already translates both products. Only its
			// residual belongs in the visible box, including on reversal mid-flight.
			for (auto& shift : tracks.shifts)
			{
				auto& box = metrics->boxes[shift.instruction];
				box.offset = box.offset + mix(shift.correction, {}, t);
			}
			if (active) effects->exits = tracks.exits;
			for (auto& exit : effects->exits)
			{
				exit.origin = mix(exit.origin, exit.end, t);
				if (exit.fade) exit.alpha *= 1 - t;
			}
			now->size = metrics->boxes.front().size;
			now->metrics = std::move(metrics);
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
