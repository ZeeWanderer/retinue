module;

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

module retinue.layout;

namespace retinue::ui
{
	namespace
	{

		// A reveal request walks mounted rows, including rows outside the moving
		// clip. Picking and focus delivery still use visible geometry exclusively.
		struct Publish
		{
			ViewTree const& tree;
			std::optional<Action> focus;
			bool moved{};

			std::optional<Rect> visit(
				Placed const& layout, Point origin, Rect clip, std::optional<std::uint64_t> destination = {})
			{
				if (!layout.routes || (!layout.routes->hasScroll && !destination && !focus)) return {};
				std::optional<Rect> result;
				for (auto& entry : layout.routes->entries)
				{
					auto pos = origin + entry.origin;
					auto bounds = entry.bounds.offset(origin);
					auto visible = bounds.intersect(clip);
					if (auto slot = std::get_if<ChildRoute>(&entry.target))
					{
						using enum ir::HitTesting::Mode;
						if (slot->mode == disabled || slot->mode == dismiss || slot->mode == raise) continue;
						if (auto row = visit(*layout.children[slot->index], pos, visible, destination)) result = row;
					}
					else if (auto route = std::get_if<ScrollRoute>(&entry.target))
					{
						auto& area = *route->area;
						auto viewport = area.viewport.offset(pos);
						auto* scroll = tree.scroll(area.action);
						auto request = scroll ? scroll->takeDestination(area.reveal) : std::nullopt;
						visible = visible.intersect(viewport);
						if (scroll && !visible.empty())
						{
							auto y = area.offset + visible.y - viewport.y;
							ScrollGeometry geometry{
								area.offset, viewport.height, area.maximum + viewport.height, y, y + visible.height};
							if (area.grid)
							{
								geometry.grid = area.grid;
								geometry.visibleItems = area.grid->visible(y, geometry.visibleEnd);
							}
							scroll->presented(geometry);
						}
						auto row = visit(*layout.children[route->child], pos + area.translation, visible, request);
						if (!row) continue;
						// Bubble the corrected bounds to enclosing scrollers. A tall
						// destination aligns to the leading edge instead of oscillating.
						auto delta = row->y < viewport.y || row->height > viewport.height ?
						                 row->y - viewport.y :
						                 std::max(0., row->bottom() - viewport.bottom());
						auto next = std::clamp(area.offset + delta, 0., area.maximum);
						if (next != area.offset && scroll && !scroll->dragging() &&
							std::clamp((*scroll)(), 0., area.maximum) == area.offset)
						{
							scroll->jump(next, area.maximum);
							row->y += area.offset - next;
							moved = true;
						}
						auto remaining = row->intersect(viewport);
						if (!remaining.empty()) result = remaining;
					}
					else if (auto marker = std::get_if<ir::ScrollTarget>(&entry.target))
					{
						if (destination == marker->id) result = bounds;
					}
					// An explicit row includes its label and sibling controls. A
					// simultaneous focus request may cover only one small button.
					else if (focus && !destination && std::holds_alternative<Target>(entry.target))
					{
						auto& item = std::get<Target>(entry.target);
						if (item.focusable() && item.handler.action == *focus) result = bounds;
					}
				}
				return result;
			}
		};

		// Point queries visit front-to-back and prune before descent. Keyboard and
		// identity queries walk the same placements, including ancestor clips.
		template <class Visit>
		bool walk(Placed const& layout, Point origin, Rect clip, ScrollArea const* enclosing, Point const* point,
			bool reverse, Visit& visit, Action* raise = nullptr, ChildRoute const* section = nullptr, bool menu = false)
		{
			if (!layout.routes || clip.empty() || (point && !clip.contains(*point))) return false;
			auto& entries = layout.routes->entries;
			auto limit = entries.size();
			bool fallback = false;
			for (std::size_t i = 0; i < limit; ++i)
			{
				auto& entry = entries[reverse ? entries.size() - 1 - i : i];
				auto visible = entry.bounds.offset(origin).intersect(clip);
				if (visible.empty() || (point && !visible.contains(*point))) continue;
				auto pos = origin + entry.origin;
				if (auto scope = std::get_if<ContextRoute>(&entry.target))
				{
					if (point && !menu) continue;
					if (visit(Control{scope->target, visible, pos}, enclosing, section)) return true;
					// A secondary hit can descend to a more specific menu, never to a sibling underneath.
					if (point)
					{
						limit = entries.size() - scope->first;
						fallback = true;
					}
				}
				else if (auto target = std::get_if<Target>(&entry.target))
				{
					if (visit(Control{*target, visible, pos, entry.field}, enclosing, section)) return true;
				}
				else if (auto slot = std::get_if<ChildRoute>(&entry.target))
				{
					auto& child = *layout.children[slot->index];
					bool blocked = slot->mode == ir::HitTesting::Mode::disabled;
					if (blocked || slot->mode == ir::HitTesting::Mode::dismiss)
					{
						// Disabled geometry still covers the game or the window
						// below, but never participates in keyboard or capture lookup.
						if (blocked && !point) continue;
						if (point)
						{
							auto hit = child.pick({point->x - pos.x, point->y - pos.y});
							if (!hit.control && !hit.scroll) continue;
						}
						if (visit(Control{slot->gate, visible, pos}, blocked ? enclosing : nullptr, nullptr))
							return true;
					}
					else
					{
						// Inactive windows are pointer-addressable, not Tab stops.
						bool peer = slot->mode == ir::HitTesting::Mode::raise;
						if (peer && !point) continue;
						auto scope = ir::HitTesting::section(slot->mode) ? slot : section;
						if (walk(child, pos, visible, enclosing, point, reverse, visit, raise, scope, menu))
						{
							if (peer && raise) *raise = slot->gate.handler.action;
							return true;
						}
					}
				}
				else if (auto route = std::get_if<ScrollRoute>(&entry.target))
				{
					auto& scroll = *route;
					if (scroll.transparent)
					{
						if (walk(*layout.children[scroll.child], pos,
								visible.intersect(scroll.area->viewport.offset(pos)), enclosing, point, reverse, visit,
								raise, section, menu))
							return true;
						continue;
					}
					auto area = *scroll.area;
					area.viewport = area.viewport.offset(pos);
					area.track = area.track.offset(pos);
					area.thumb = area.thumb.offset(pos);
					auto thumb = area.grab_bounds().intersect(visible);
					if (!thumb.empty() && (!point || thumb.contains(*point)) &&
						visit(Control{scroll.thumb, thumb, {area.thumb.x, area.thumb.y}}, &area, section))
						return true;
					if (!point && thumb.empty() && visit(std::nullopt, &area, section)) return true;
					if (walk(*layout.children[scroll.child], pos + area.translation, visible.intersect(area.viewport),
							&area, point, reverse, visit, raise, section, menu))
						return true;
					if (point) return visit(std::nullopt, &area, section);
				}
			}
			return fallback;
		}

		Pick find(Placed const& layout, Point const* point, Target const* identity, bool menu = false)
		{
			Pick result;
			auto visit = [&](std::optional<Control> item, ScrollArea const* scroll, ChildRoute const*)
			{
				// A menu on a container is a fallback, not an extra control.
				// Reverse traversal sees it before more specific child handlers.
				if (point && item && item->target.handler.role == Role::context)
				{
					result.control = item;
					if (scroll) result.scroll = *scroll;
					return false;
				}
				if (item && item->target.handler.passive())
				{
					auto& handler = item->target.handler;
					if (point && handler.role == Role::hover) result.regions.push_back(handler.action);
					else if (point && !result.anchor)
						result.anchor = HoverAnchor{handler.action, item->visible, handler.role == Role::continuation};
					return false;
				}
				if (identity && (!item || item->target != *identity)) return false;
				if (!result.control || (item && item->target.handler.has_menu)) result.control = item;
				if (scroll) result.scroll = *scroll;
				return true;
			};
			walk(layout, {}, layout.hit_bounds(), nullptr, point, true, visit, &result.raise, nullptr, menu);
			return result;
		}

	} // namespace

	bool Placed::publishScroll(ViewTree const& tree, std::optional<Action> focus) const
	{
		Publish publication{tree, focus};
		publication.visit(*this, {}, hit_bounds());
		return publication.moved;
	}
	Pick Placed::pick(Point point) const
	{
		return find(*this, &point, nullptr);
	}
	Pick Placed::contextAt(Point point) const
	{
		return find(*this, &point, nullptr, true);
	}
	Pick Placed::locate(Target const& id) const
	{
		return find(*this, nullptr, &id);
	}

	std::optional<Control> Placed::focusTarget(Action action) const
	{
		std::optional<Control> result;
		auto visit = [&](std::optional<Control> item, ScrollArea const*, ChildRoute const*)
		{
			if (!item || !item->target.focusable() || item->target.handler.action != action) return false;
			result = item;
			return true;
		};
		walk(*this, {}, hit_bounds(), nullptr, nullptr, false, visit);
		return result;
	}

	std::vector<Rect> Placed::input_regions() const
	{
		std::vector<Rect> boxes;
		auto collect = [&](this auto const& self, Placed const& layout, Point origin, Rect clip) -> void
		{
			if (!layout.routes) return;
			for (auto& entry : layout.routes->entries)
			{
				auto visible = entry.bounds.offset(origin).intersect(clip);
				if (visible.empty()) continue;
				if (auto child = std::get_if<ChildRoute>(&entry.target))
					self(*layout.children[child->index], origin + entry.origin, visible);
				else if (auto port = std::get_if<ScrollRoute>(&entry.target); port && port->transparent)
					self(*layout.children[port->child], origin + entry.origin,
						visible.intersect(port->area->viewport.offset(origin + entry.origin)));
				else if (std::holds_alternative<ir::ScrollTarget>(entry.target)) continue;
				else if (auto target = std::get_if<Target>(&entry.target); target && target->handler.passive())
					continue; // A passive observer must not take clicks from the game.
				else
					// A scroll viewport also consumes input between items.
					boxes.push_back(visible);
			}
		};
		collect(*this, {}, hit_bounds());
		return boxes;
	}

	std::optional<Control> Placed::tab(std::optional<Target> from, bool reverse) const
	{
		std::optional<Control> first, next;
		auto visit = [&](std::optional<Control> item, ScrollArea const*, ChildRoute const*)
		{
			if (!item || !item->target.focusable()) return false;
			if (!first) first = item;
			if (!from)
			{
				next = item;
				return true;
			}
			if (*from == item->target) from.reset();
			return false;
		};
		walk(*this, {}, hit_bounds(), nullptr, nullptr, reverse, visit);
		return next ? next : first;
	}

	KeyboardPath Placed::keyboard(std::optional<Target> from, bool reverse) const
	{
		// Section identity only needs to survive this walk of the accepted layout.
		// No per-control group registry or focus state in the application model.
		struct Section
		{
			ChildRoute const* route;
			std::optional<Control> first;
			std::optional<ScrollArea> scroll;
		};
		std::vector<Section> sections;
		std::optional<std::size_t> active, primary;
		auto visit = [&](std::optional<Control> item, ScrollArea const* area, ChildRoute const* route)
		{
			if (!route) return false;
			bool stop = item && item->target.focusable();
			if (!stop && (!area || !area->maximum)) return false;
			auto i = std::ranges::find(sections, route, &Section::route);
			if (i == sections.end())
			{
				if (route->mode == ir::HitTesting::Mode::primarySection) primary = sections.size();
				sections.push_back({route, {}, {}});
				i = sections.end() - 1;
			}
			if (stop && !i->first) i->first = item;
			bool selected = stop && from && item->target == *from;
			if (selected) active = std::size_t(i - sections.begin());
			if (area && area->maximum && (selected || !i->scroll)) i->scroll = *area;
			return false;
		};
		walk(*this, {}, hit_bounds(), nullptr, nullptr, false, visit);
		if (sections.empty()) return {};
		KeyboardPath path;
		auto index = active ? active : primary;
		if (index) path.scroll = sections[*index].scroll;
		auto n = sections.size();
		auto start = index.value_or(reverse ? 0 : n - 1);
		for (std::size_t k = 1; k <= n; ++k)
		{
			auto& next = sections[(start + (reverse ? n - k : k)) % n];
			if (next.first)
			{
				path.next = next.first;
				break;
			}
		}
		return path;
	}

} // namespace retinue::ui
