module;

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

module retinue.layout;
import :field_p;
import retinue.compute;

namespace retinue::ui
{

	namespace
	{

		bool valid(double v)
		{
			return v >= 0 && std::isfinite(v);
		}

		// Unrestricted edges take their limits from the actual ink or hit rectangle.
		// Never send an unbounded extent to the renderer.
		struct Limits
		{
			static constexpr double open = std::numeric_limits<double>::infinity();
			double left = -open, top = -open, right = open, bottom = open;

			void restrict_to(Rect bounds, Edge edges)
			{
				if (has(edges, Edge::leading)) left = std::max(left, bounds.x);
				if (has(edges, Edge::top)) top = std::max(top, bounds.y);
				if (has(edges, Edge::trailing)) right = std::min(right, bounds.right());
				if (has(edges, Edge::bottom)) bottom = std::min(bottom, bounds.bottom());
			}

			Rect apply(Rect r) const
			{
				auto x = std::max(left, r.x), y = std::max(top, r.y);
				return {
					x, y, std::max(0., std::min(right, r.right()) - x), std::max(0., std::min(bottom, r.bottom()) - y)};
			}
		};

		Point position(Geometry const& box, ir::Operand op)
		{
			if (auto move = op.get<ir::Offset>()) return box.offset + move->delta;
			return box.offset;
		}

		auto viewport(ir::Viewport const& port, Size size, double height)
		{
			auto& frame = port.area;
			Point start{};
			if (port.sizing == ir::Viewport::Sizing::precomputed)
			{
				// A virtual grid mounts only a slice. Its clip and thumb follow the
				// presented box, but its range belongs to the whole collection.
				if (size.width == frame->viewport.width + frame->track.width && size.height == frame->viewport.height)
					return frame;
				height = frame->content_height;
				start = {frame->translation.x, frame->translation.y + frame->offset};
			}
			return ir::scroll_area({size, frame->track.width, frame->color, frame->indicator}, frame->action,
				frame->offset, height, start, frame->scale, frame->reveal, frame->grid);
		}

		// Diagnostics follow the visible placement, including interpolated geometry.
		// Unlike routes, non-interactive labels and images are inspectable too.
		void inspect_region(Placed const& out, Point origin, Limits clip, std::vector<RegionBounds>& result)
		{
			auto& body = *out.program->body;
			auto names = body.landmarks();
			if (names.empty() && out.children.empty()) return;
			auto visit = [&](this auto const& self, std::size_t i, Point world, Limits limits) -> void
			{
				auto op = body[i].op;
				auto& box = out.metrics->boxes[i];
				world = world + position(box, op);
				Rect bounds{world.x, world.y, box.size.width, box.size.height};
				if (auto opacity = op.get<ir::Opacity>();
					opacity && !(out.effects ? out.effects->opacity[i] : opacity->value))
					return;
				if (auto mask = op.get<ir::Clip>()) limits.restrict_to(bounds, mask->edges);
				if (limits.left >= limits.right || limits.top >= limits.bottom) return;
				for (auto name : names)
					if (name.slot == i)
					{
						auto visible = limits.apply(bounds);
						if (!visible.empty()) result.push_back({name.name, bounds, visible});
					}
				if (auto port = op.get<ir::Viewport>())
				{
					auto& child = *out.children[body[i + 1].op.get<ir::Mount>()->index];
					auto area = viewport(*port, box.size, child.size.height);
					limits.restrict_to(area->viewport.offset(world), Edge::all);
					inspect_region(child, world + area->translation, limits, result);
					return;
				}
				if (auto mounts = op.get<ir::Mount>())
				{
					auto range = mounts->visible(*out.metrics);
					for (auto j = range.index; j < range.index + range.count; ++j)
					{
						if (out.effects && !out.effects->alpha[j]) continue;
						auto delta = range.count == 1 ? Point{} : out.metrics->offsets[j];
						inspect_region(*out.children[j], world + delta, limits, result);
					}
					return;
				}
				if (auto layer = op.get<ir::Decoration>(); layer && layer->kind == DecorationKind::mask)
					return self(i + 1, world, limits);
				for (auto j = i + 1; j < body[i].end; j = body[j].end) self(j, world, limits);
			};
			if (!body.empty()) visit(0, origin, clip);
		}

		paint::Scene recolor(Placed const& prior, ir::Body const& body, std::uint64_t sites)
		{
			auto& plan = body.paint();
			auto& old = *prior.program->body;
			// A transparent or empty command can be absent from the accepted
			// list. Require every producer, and no simultaneous translation.
			if ((sites & ~plan.colors) || prior.effects || body.code.data() != old.code.data() ||
				prior.ink->ops().size() != std::size_t(std::popcount(plan.colors)))
				return {};
			auto edit = paint::Recorder::editing(*prior.ink);
			std::size_t next{};
			for (auto step : plan.steps)
			{
				if (step.kind != ir::PaintStep::Kind::draw) continue;
				auto index = next++;
				auto i = step.instruction;
				auto bit = std::uint64_t{1} << i;
				if (!(sites & bit)) continue;
				auto op = body[i].op;
				if (auto fill = op.get<ir::Fill>())
				{
					auto previous = old[i].op.get<ir::Fill>();
					if (previous->radius != fill->radius || previous->circle != fill->circle ||
						!edit.recolor(index, fill->color))
						return {};
				}
				else if (auto background = op.get<ir::Backdrop>())
				{
					auto previous = old[i].op.get<ir::Backdrop>();
					if (previous->radius != background->radius || previous->inset != background->inset ||
						!edit.recolor(index, background->color))
						return {};
				}
				else if (auto border = op.get<ir::Border>())
				{
					auto previous = old[i].op.get<ir::Border>();
					if (previous->radius != border->radius || previous->width != border->width ||
						!edit.recolor(index, border->color))
						return {};
				}
				else if (auto label = op.get<ir::Label>())
				{
					// Changes to text metrics require measurement, not a paint delta.
					if (!edit.recolor(index, label->style.color)) return {};
				}
				else return {};
				sites &= ~bit;
				if (!sites) break;
			}
			return std::move(edit).finish().value_or(nullptr);
		}

		struct Record
		{
			Placed& out;
			ir::Body const& body;
			std::uint8_t demand;
			Routes actions;

			void route(Route route, Limits clip)
			{
				if (!(demand & ir::routes)) return;
				route.bounds = clip.apply(route.bounds);
				if (route.bounds.empty()) return;
				actions.bounds = actions.bounds.enclosing(route.bounds);
				if (auto slot = std::get_if<ChildRoute>(&route.target))
				{
					auto& child = out.children[slot->index]->routes;
					actions.needsPublication |= child && child->needsPublication;
				}
				else if (std::holds_alternative<ScrollRoute>(route.target)) actions.needsPublication = true;
				else if (auto target = std::get_if<Target>(&route.target);
					target && target->handler.role == Role::geometry)
					actions.needsPublication = true;
				actions.entries.push_back(route);
			}

			Point advance(Point start, std::size_t first, std::size_t end) const
			{
				for (auto i = first; i < end; ++i) start = start + out.metrics->boxes[i].offset;
				return start;
			}

			void draw(std::size_t i, paint::Recorder& canvas, Point origin) const
			{
				auto site = paint::DrawSite::mounted(out.program->identity, std::uint32_t(i));
				auto op = body[i].op;
				auto size = out.metrics->boxes[i].size;
				Rect local{origin.x, origin.y, size.width, size.height};
				if (auto label = op.get<ir::Label>())
				{
					auto& text = out.metrics->labels[body.code[i].label].text;
					canvas.draw(paint::Label{text, origin, label->style.color});
				}
				else if (auto drawing = op.get<ir::Drawing>())
				{
					canvas.place(drawing->scene, origin, local);
				}
				else if (auto picture = op.get<ir::Picture>())
				{
					if (!picture->image || local.empty()) return;
					auto& image = *picture->image;
					if (picture->sizing == ir::Picture::Sizing::fit)
					{
						auto scale = std::min(local.width / image.width(), local.height / image.height());
						auto w = image.width() * scale, h = image.height() * scale;
						local = {local.x + (local.width - w) * .5, local.y + (local.height - h) * .5, w, h};
					}
					canvas.draw(paint::Picture{image, local, 0, picture->interpolation, site});
				}
				else if (auto vector = op.get<ir::Vector>())
				{
					canvas.vector(vector->path, origin, vector->color, vector->stroke);
				}
				else if (auto fill = op.get<ir::Fill>())
				{
					auto r = fill->radius;
					if (fill->circle)
					{
						r = std::min(local.width, local.height) / 2;
						local = {local.x + local.width / 2 - r, local.y + local.height / 2 - r, 2 * r, 2 * r};
					}
					canvas.draw(paint::Shape{local, fill->color, r, 0, site});
				}
				else if (auto background = op.get<ir::Backdrop>())
				{
					auto [top, right, bottom, left] = background->inset;
					Rect fill{local.x + left, local.y + top, local.width - left - right, local.height - top - bottom};
					if (!fill.empty()) canvas.draw(paint::Shape{fill, background->color, background->radius, 0, site});
				}
				else if (auto shadow = op.get<ir::InnerShadow>())
					canvas.inner_shadow({local, shadow->color, shadow->blur, shadow->spread, shadow->radius, site});
				else if (auto border = op.get<ir::Border>(); border && !local.empty())
				{
					auto w = std::min({border->width, local.width, local.height});
					if (w > 0)
					{
						auto r = std::min({border->radius, local.width / 2, local.height / 2});
						if (w == local.width || w == local.height)
							canvas.draw(paint::Shape{local, border->color, r, 0, site});
						else
							canvas.draw(
								paint::Shape{local.expand(-w / 2), border->color, std::max(0., r - w / 2), w, site});
					}
				}
			}

			void mount(std::size_t i, paint::Recorder& canvas, Point origin, Point world, Limits clip)
			{
				// Exits retain the old child position, relative to the current parent.
				if (out.effects && (demand & ir::ink))
					for (auto& exit : out.effects->exits)
						if (exit.instruction == i) canvas.place(exit.ink, origin + exit.origin, {}, exit.alpha);
				auto range = body[i].op.get<ir::Mount>()->visible(*out.metrics);
				auto delta = out.metrics->boxes[i].offset;
				origin = origin + delta;
				world = world + delta;
				if ((demand & ir::ink) && body.paint().forwards && !out.effects && origin == Point{} &&
					out.children.size() == 1 && range.count == 1 && !range.index)
				{
					auto& child = out.children.front()->ink;
					if (!child->facts().isolation)
					{
						out.ink = child;
						demand &= ~ir::ink;
						if (!(demand & ir::routes)) return;
					}
				}
				for (auto j = range.index; j < range.index + range.count; ++j)
				{
					auto offset = range.count == 1 ? Point{} : out.metrics->offsets[j];
					auto& placed = out.children[j];
					auto alpha = out.effects ? out.effects->alpha[j] : 1.;
					if (!alpha) continue;
					if (demand & ir::ink) canvas.place(placed->ink, origin + offset, {}, alpha);
					if (demand & ir::routes)
						route({placed->hit_bounds().offset(world + offset), j, world + offset}, clip);
				}
			}

			Status input(std::size_t cursor, ir::PaintStep step, paint::Recorder& canvas, Point origin, Point parent,
				Limits clip)
			{
				std::size_t i = step.instruction;
				auto op = body[i].op;
				auto world = advance(parent, step.first, i + 1);
				auto size = out.metrics->boxes[i].size;
				Rect bounds{world.x, world.y, size.width, size.height};
				if (auto target = op.get<ir::ScrollTarget>())
				{
					route({bounds, *target, world}, clip);
				}
				else if (auto handler = op.get<Handler>())
				{
					if (!handler->passive() && handler->role != Role::context)
						route({bounds, Target{out.program->identity, i, *handler}, world}, clip);
				}
				else if (auto hits = op.get<ir::HitTesting>(); hits && hits->mode != ir::HitTesting::Mode::normal)
				{
					if (hits->action.command || hits->mode == ir::HitTesting::Mode::disabled ||
						ir::HitTesting::section(hits->mode))
					{
						// The scope is a single mount. Keep its exact hit regions,
						// including protrusions and holes between controls.
						auto index = body[i + 1].op.get<ir::Mount>()->index;
						Target gate{out.program->identity, i, {hits->action, Role::pointer}};
						route({out.children[index]->hit_bounds().offset(world), ChildRoute{index, gate, hits->mode},
								  world},
							clip);
					}
					clip.restrict_to({}, Edge::all);
				}
				// Input scopes do not own a paint transform. Their children's
				// offset ranges include this box even when routes aren't requested.
				auto first = actions.entries.size();
				if (auto status = record(cursor, step.end, canvas, origin, parent, clip); !status) return status;
				// Reverse picking encounters the region before any nested button.
				if (auto handler = op.get<Handler>(); handler && handler->action.command)
				{
					Target target{out.program->identity, i, *handler};
					if (handler->role == Role::context) route({bounds, ContextRoute{target, first}, world}, clip);
					else if (handler->passive()) route({bounds, target, world}, clip);
				}
				return {};
			}

			Status group(
				std::size_t cursor, ir::PaintStep step, paint::Recorder& canvas, Point origin, Point world, Limits clip)
			{
				std::size_t i = step.instruction;
				auto op = body[i].op;
				auto const& box = out.metrics->boxes[i];
				Rect local{origin.x, origin.y, box.size.width, box.size.height};
				Rect bounds{world.x, world.y, box.size.width, box.size.height};
				if (auto layer = op.get<ir::Decoration>())
				{
					if (layer->kind == DecorationKind::mask)
					{
						if (demand & ir::ink)
							canvas.masked(out.children[0]->ink, out.children[1]->ink, out.metrics->boxes[i + 2].offset);
						route({out.children[0]->hit_bounds().offset(world), 0u, world}, clip);
						return {};
					}
					auto first = layer->kind == DecorationKind::background ? i + 2 : i + 1;
					auto second = first == i + 1 ? i + 2 : i + 1;
					mount(first, canvas, origin, world, clip);
					mount(second, canvas, origin, world, clip);
					return {};
				}
				if (auto port = op.get<ir::Viewport>())
				{
					auto index = body[i + 1].op.get<ir::Mount>()->index;
					auto& placed = out.children[index];
					auto frame = viewport(*port, box.size, placed->size.height);
					auto& area = *frame;
					if (demand & ir::ink)
					{
						auto viewport = area.viewport.offset(origin);
						canvas.place(placed->ink, origin + area.translation, viewport);
						// Stationary edge indications belong to the viewport, never to a
						// translated row or to the scroll track.
						auto edge = [&](Color color, bool bottom)
						{
							if (!(color.argb >> 24) || viewport.empty()) return;
							auto band = [&](double points)
							{
								double h = std::min(points * area.scale, viewport.height);
								return Rect{viewport.x, bottom ? viewport.bottom() - h : viewport.y, viewport.width, h};
							};
							canvas.fade({band(4), color, bottom});
							canvas.draw(paint::Shape{band(1), color});
						};
						if (area.offset > 0) edge(area.indicator.topShadow, false);
						if (area.offset < area.maximum) edge(area.indicator.bottomShadow, true);
					}
					bool transparent = port->sizing == ir::Viewport::Sizing::overflow && !area.maximum;
					Target thumb{out.program->identity, i, {area.action, Role::thumb}};
					route({bounds, ScrollRoute{frame, index, thumb, transparent}, world}, clip);
					if ((demand & ir::ink) && !area.thumb.empty())
					{
						if (area.indicator.background.argb >> 24)
							canvas.draw(paint::Shape{area.track.offset(origin), area.indicator.background, 0});
						canvas.draw(paint::Shape{
							area.thumb.offset(origin), area.color, area.indicator.rounded ? area.thumb.width / 2 : 0.});
					}
					return {};
				}
				else if (auto edit = op.get<ir::Field>())
				{
					auto& text = out.metrics->labels[body.code[i].label].text;
					auto field = detail::field_layout(*edit, text, box.size);
					if (demand & ir::ink)
					{
						auto result = detail::draw_field(canvas, *edit, field, local);
						if (!result) return result;
					}
					if (demand & ir::routes)
					{
						Target target{out.program->identity, i, {edit->action, Role::editor}};
						route({bounds, target, world, std::make_shared<FieldLayout const>(std::move(field))}, clip);
					}
					return {};
				}
				auto opacity = op.get<ir::Opacity>();
				auto alpha = opacity ? (out.effects ? out.effects->opacity[i] : opacity->value) : 1.;
				auto clips = op.get<ir::Clip>();
				if (alpha == 0) return {};
				if (clips) clip.restrict_to(bounds, clips->edges);
				auto place = [&](auto ink)
				{
					std::optional<Rect> mask;
					if (clips)
					{
						if (clips->edges == Edge::all) mask = local;
						else
						{
							Limits limit;
							limit.restrict_to(local, clips->edges);
							mask = limit.apply(ink->bounds().offset(origin));
						}
					}
					canvas.place(std::move(ink), origin, mask, alpha);
				};
				if (!out.effects && body.code[i].end == i + 2 && out.metrics->boxes[i + 1].offset == Point{})
				{
					if (auto mount = body[i + 1].op.get<ir::Mount>(); mount && mount->count == 1)
					{
						auto& child = out.children[mount->index];
						if (demand & ir::ink) place(child->ink);
						route({child->hit_bounds().offset(world), mount->index, world}, clip);
						return {};
					}
				}
				paint::Recorder nested;
				if (auto status = record(cursor, step.end, nested, {}, world, clip); !status) return status;
				if (!(demand & ir::ink)) return {};
				auto group = std::move(nested).finish();
				if (!group) return std::unexpected(group.error());
				place(std::move(*group));
				return {};
			}

			Status record(
				std::size_t cursor, std::size_t end, paint::Recorder& canvas, Point origin, Point world, Limits clip)
			{
				using Kind = ir::PaintStep::Kind;
				auto steps = body.paint().steps;
				while (cursor < end)
				{
					auto step = steps[cursor++];
					if (!(step.products & demand))
					{
						if (step.kind != Kind::input) cursor = step.end;
						continue;
					}
					std::size_t i = step.instruction;
					if (step.kind == Kind::draw)
					{
						draw(i, canvas, advance(origin, step.first, i + 1));
						continue;
					}
					if (step.kind == Kind::input)
					{
						if (auto status = input(cursor, step, canvas, origin, world, clip); !status) return status;
						cursor = step.end;
						continue;
					}
					auto local = advance(origin, step.first, i);
					auto parent = advance(world, step.first, i);
					if (step.kind == Kind::mount)
					{
						mount(i, canvas, local, parent, clip);
						continue;
					}
					auto delta = position(out.metrics->boxes[i], body[i].op);
					auto status = step.kind == Kind::translate ?
					                  record(cursor, step.end, canvas, local + delta, parent + delta, clip) :
					                  group(cursor, step, canvas, local + delta, parent + delta, clip);
					if (!status) return status;
					cursor = step.end;
				}
				return {};
			}
		};

		struct Input
		{
			ir::Snapshot program;
			Proposal proposal;
			Fonts fonts;
			Layout prior;
			ir::Measured measured{};

			ir::Measured prepared(std::size_t index) const
			{
				if (measured) return measured->children[index];
				auto layout = (*program->body)[0].op.get<ir::Arrangement>();
				if (layout && index < layout->measured.size()) return layout->measured[index];
				return {};
			}

			bool current() const
			{
				return prior && prior->program == program && prior->fonts == fonts &&
				       prior->proposal.baselines == proposal.baselines &&
				       program->reads.accepts(prior->proposal, proposal);
			}

			std::vector<bool> proposals(std::span<Proposal> slots) const
			{
				auto deferred = detail::proposals(*program->body, proposal, slots);
				if (measured && !deferred.empty())
				{
					// The prefix negotiated the axes before the parent requested guides.
					for (std::size_t i = 0; i < slots.size(); ++i)
						if (deferred[i])
						{
							auto& fixed = measured->children[i]->proposal;
							slots[i] = {fixed.width, fixed.height, slots[i].baselines};
						}
					deferred.clear();
				}
				else detail::reuse_offers(program, proposal, fonts, prior, slots, deferred);
				return deferred;
			}

			struct Matches
			{
				std::size_t first{}, previous{};
				bool indexed{};
				std::unordered_map<std::uint64_t, std::size_t> moved;

				Matches(ir::Matrix const* matrix, Layout const& prior)
				{
					if (!matrix || !prior) return;
					if (auto old = (*prior->program->body)[0].op.get<ir::Matrix>())
					{
						first = matrix->first;
						previous = old->first;
					}
				}
			};

			Layout match(std::size_t i, Matches& matches) const
			{
				if (!prior || prior->children.empty()) return {};
				auto const& old = prior->children;
				auto const& next = program->children;
				auto id = next[i]->identity;
				auto index = matches.first + i;
				if (index >= matches.previous)
				{
					auto j = index - matches.previous;
					if (j < old.size() && old[j]->program->identity == id) return old[j];
				}
				// The prior layout may predate several owner updates. Only equal
				// lifetime IDs prove a match. Index just the unpaired remainder.
				if (!matches.indexed)
				{
					matches.indexed = true;
					for (std::size_t j = 0; j < old.size(); ++j)
					{
						auto at = matches.previous + j;
						auto key = old[j]->program->identity;
						if (at >= matches.first && at - matches.first < next.size() &&
							next[at - matches.first]->identity == key)
							continue;
						matches.moved.emplace(key, j);
					}
				}
				auto it = matches.moved.find(id);
				return it == matches.moved.end() ? nullptr : old[it->second];
			}

			// Grid peers are independent. Keep a cell's descendants on its lane
			// during mount and reflow, pruning accepted subtrees by their own inputs.
			Result<Layout> resolveCell(compute::Team& team) const
			{
				if (team.cancelled()) return fail(Errc::cancelled, "grid layout");
				if (current()) return prior;
				auto count = program->children.size();
				if (!count) return solve({});
				auto& body = *program->body;
				bool decoration = body[0].op.get<ir::Decoration>() != nullptr;
				std::array<Proposal, 4> local;
				std::vector<Proposal> extra;
				if (count > local.size()) extra.resize(count);
				auto slots = extra.empty() ? std::span(local).first(count) : std::span(extra);
				auto deferred = proposals(slots);
				Matches matches(body[0].op.get<ir::Matrix>(), prior);
				std::vector<Layout> children(count);
				for (std::size_t i = 0; i < count; ++i)
				{
					if (!deferred.empty() && deferred[i]) continue;
					if (decoration && i == 1) slots[i] = {children[0]->size.width, children[0]->size.height};
					Input child{program->children[i], slots[i], fonts, match(i, matches), prepared(i)};
					auto placed = child.resolveCell(team);
					if (!placed) return std::unexpected(placed.error());
					children[i] = std::move(*placed);
				}
				return solve(std::move(children), deferred.empty() ? nullptr : &team);
			}

			ir::Delta changes(std::vector<Layout> const& children) const
			{
				constexpr ir::Delta remeasure{.mask = ir::measure};
				if (!prior || !program->reads.accepts(prior->proposal, proposal) ||
					prior->children.size() != children.size() || (program->body->label_count && prior->fonts != fonts))
					return remeasure;
				auto diff = program->difference(*prior->program);
				diff.mask &= ~ir::behavior;
				if (diff.mask & (ir::measure | ir::place)) return remeasure;
				// A parent forwards a slot's hit envelope and publication flag,
				// never the individual controls within it.
				for (std::size_t i = 0; i < children.size(); ++i)
				{
					auto& child = children[i];
					auto& old = prior->children[i];
					if (old == child) continue;
					if (!detail::same_measurement(*child, *old)) return remeasure;
					if (child->ink != old->ink) diff.mask |= ir::ink;
					if (child->hit_bounds() != old->hit_bounds() ||
						(child->routes && child->routes->needsPublication) !=
							(old->routes && old->routes->needsPublication))
						diff.mask |= ir::routes;
				}
				return diff;
			}

			Result<Layout> solve(std::vector<Layout> children, compute::Team* deferred = nullptr) const
			{
				auto diff = deferred ? ir::Delta{.mask = ir::measure} : changes(children);
				auto mask = diff.mask;
				auto placed = std::make_shared<Placed>();
				placed->program = program;
				placed->fonts = fonts;
				placed->proposal = proposal;
				placed->children = std::move(children);
				auto mounted = [&](std::size_t i) -> ir::Dimensions const&
				{
					return *placed->children[i];
				};
				if (mask & ir::measure)
				{
					if (deferred)
					{
						// Fixed siblings have joined. Resolve only the omitted mounts
						// on this lane, with the final proposal from the stack.
						Matches matches(nullptr, prior);
						auto status = detail::measure_node(*placed, prior.get(), mounted,
							[&](std::size_t i, Proposal p) -> Status
							{
								if (placed->children[i]) return {};
								Input child{program->children[i], p, fonts, match(i, matches), prepared(i)};
								auto result = child.resolveCell(*deferred);
								if (!result) return std::unexpected(result.error());
								placed->children[i] = std::move(*result);
								return {};
							});
						if (!status) return std::unexpected(status.error());
					}
					else if (measured) detail::reuse_measurement(*placed, *measured, mounted);
					else if (auto status = detail::measure_node(*placed, prior.get(), mounted); !status)
						return std::unexpected(status.error());
					mask = ir::ink | ir::routes;
				}
				else detail::reuse_measurement(*placed, *prior, mounted);
				if (!(mask & ir::ink)) placed->ink = prior->ink;
				else if (diff.sites && (placed->ink = recolor(*prior, *program->body, diff.sites))) mask &= ~ir::ink;
				if (!(mask & ir::routes)) placed->routes = prior->routes;
				if (mask)
				{
					auto status = record_products(*placed, mask);
					if (!status) return std::unexpected(status.error());
				}
				return placed;
			}
		};

		using Product = compute::Product<Layout>;

		Product lower(compute::Graph& graph, Input root)
		{
			if (root.current()) return graph.input(std::move(root.prior));
			auto const& region = *root.program;
			if (root.prior && root.prior->program->identity != region.identity) root.prior.reset();
			if ((*region.body)[0].op.get<ir::Decoration>())
			{
				auto prior = [&](unsigned index) -> Layout
				{
					return root.prior ? root.prior->children[index] : Layout{};
				};
				auto primary =
					lower(graph, {region.children[0], root.proposal, root.fonts, prior(0), root.prepared(0)});
				auto old = prior(1);
				return graph.produce(
					[root = std::move(root), old = std::move(old)](
						compute::Team& team, Layout const& content) -> Result<Layout>
					{
						Input secondary{root.program->children[1], {content->size.width, content->size.height},
							root.fonts, old, root.prepared(1)};
						auto decorate = [&]() -> Result<Layout>
						{
							if (secondary.current()) return old;
							if (old && old->program->identity != secondary.program->identity) secondary.prior.reset();
							if (secondary.program->children.empty()) return secondary.solve({});
							compute::Graph dependent;
							auto next = lower(dependent, std::move(secondary));
							return std::move(dependent).resolve(team, next);
						};
						auto result = decorate();
						if (!result) return std::unexpected(result.error());
						return root.solve({content, *result});
					},
					primary);
			}
			auto count = region.children.size();
			if (count == 0)
			{
				return graph.produce([root = std::move(root)](compute::Team&) { return root.solve({}); });
			}
			std::vector<Proposal> slots(count);
			auto deferred = root.proposals(slots);
			std::vector<Layout> children(count);
			std::vector<Product> dependencies;
			std::vector<std::size_t> indices;
			std::vector<std::pair<std::size_t, Input>> lanes;
			auto matrix = (*region.body)[0].op.get<ir::Matrix>();
			Input::Matches matches(matrix, root.prior);
			for (std::size_t i = 0; i < count; ++i)
			{
				if (!deferred.empty() && deferred[i]) continue;
				Input child{region.children[i], slots[i], root.fonts, root.match(i, matches), root.prepared(i)};
				if (child.current()) children[i] = std::move(child.prior);
				else if (child.program->children.empty() ||
						 (matrix && (!child.prior || child.proposal != child.prior->proposal)))
					lanes.emplace_back(i, std::move(child));
				else
				{
					indices.push_back(i);
					dependencies.push_back(lower(graph, std::move(child)));
				}
			}
			return graph.gather<Layout>(dependencies,
				[root = std::move(root), children = std::move(children), indices = std::move(indices),
					lanes = std::move(lanes), late = !deferred.empty()](
					compute::Team& team, compute::Reads<Layout> ready) mutable -> Result<Layout>
				{
					for (std::size_t i = 0; i < ready.size(); ++i) children[indices[i]] = ready[i];
					std::vector<Status> statuses(lanes.size());
					team.lanes(unsigned(lanes.size()),
						[&](unsigned i) noexcept
						{
							auto& [index, input] = lanes[i];
							auto result = input.program->children.empty() ? input.solve({}) : input.resolveCell(team);
							if (result) children[index] = std::move(*result);
							else statuses[i] = std::unexpected(result.error());
						});
					for (auto& status : statuses)
						if (!status) return std::unexpected(status.error());
					return root.solve(std::move(children), late ? &team : nullptr);
				});
		}

	} // namespace

	std::vector<RegionBounds> Placed::inspect() const
	{
		std::vector<RegionBounds> result;
		inspect_region(*this, {}, {0, 0, size.width, size.height}, result);
		return result;
	}

	Status record_products(Placed& out, std::uint8_t demand)
	{
		auto& body = *out.program->body;
		Record record{out, body, demand, {}};
		paint::Recorder canvas;
		if (auto status = record.record(0, body.paint().steps.size(), canvas, {}, {}, {}); !status) return status;
		if (record.demand & ir::ink)
		{
			auto ink = std::move(canvas).finish();
			if (!ink) return std::unexpected(ink.error());
			out.ink = std::move(*ink);
		}
		if (demand & ir::routes)
		{
			if (record.actions.entries.empty()) out.routes.reset();
			else out.routes = std::make_shared<Routes const>(std::move(record.actions));
		}
		return {};
	}

	compute::Product<Layout> arrange(
		compute::Graph& graph, ir::Snapshot tree, Proposal proposal, Fonts fonts, Layout previous)
	{
		if (!tree || (proposal.width && !valid(*proposal.width)) || (proposal.height && !valid(*proposal.height)))
		{
			return graph.produce([](compute::Team&) -> Result<Layout> { return fail(Errc::invalid, "layout input"); });
		}
		return lower(graph, {std::move(tree), proposal, std::move(fonts), std::move(previous)});
	}

} // namespace retinue::ui
