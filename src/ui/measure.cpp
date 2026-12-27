module;

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

module retinue.ui;

namespace retinue::ui::detail
{
	namespace
	{
		Result<paint::Text> truncate_tail(
			std::string const& label, paint::Text const& text, paint::Typography font, double width)
		{
			std::string_view suffix = "\u2026";
			auto mark = paint::shape(suffix, font);
			if (!mark) return std::unexpected(mark.error());
			if (!(*mark)->missing.empty())
			{
				suffix = "...";
				mark = paint::shape(suffix, font);
				if (!mark) return std::unexpected(mark.error());
			}
			if ((*mark)->width > width) return paint::shape("", font);
			// The caret map is in logical grapheme order even for mixed-direction text.
			// Estimate the cut there, then reshape the joined prefix for ligatures and bidi.
			auto& clusters = text->lines.front().clusters;
			double used = (*mark)->width;
			std::size_t count = 0;
			for (auto& c : clusters)
			{
				used += std::abs(c.trailing - c.leading);
				if (used > width) break;
				++count;
			}
			std::size_t low = 0, high = count;
			while (low < high)
			{
				auto attempt = low == 0 && high == count ? count : low + (high - low + 1) / 2;
				auto prefix = label.substr(0, clusters[attempt - 1].end);
				auto shaped = paint::shape(prefix.append(suffix), font);
				if (!shaped) return std::unexpected(shaped.error());
				if ((*shaped)->width > width) high = attempt - 1;
				else
				{
					mark = std::move(shaped);
					low = attempt;
				}
			}
			return mark;
		}

		double align(auto alignment, double slack)
		{
			return alignmentFraction(alignment) * slack;
		}

		Point align(Alignment alignment, Size outer, Size inner)
		{
			return {align(alignment.horizontal, outer.width - inner.width),
				align(alignment.vertical, outer.height - inner.height)};
		}

		Proposal propose(ir::Step const& node, Proposal p)
		{
			auto const& op = node.op;
			if (op.get<ir::Row>()) p.width.reset();
			else if (op.get<ir::Column>()) p.height.reset();
			else if (auto lines = op.get<ir::Lines>())
			{
				if (lines->horizontal) p.height.reset();
				else p.width.reset();
			}
			else if (auto ideal = op.get<ir::Ideal>())
			{
				if (ideal->horizontal) p.width.reset();
				if (ideal->vertical) p.height.reset();
			}
			else if (auto port = op.get<ir::Viewport>(); port && port->sizing != ir::Viewport::Sizing::precomputed)
				p = {port->area->viewport.width, {}};
			else if (auto grid = op.get<ir::Matrix>()) p = {grid->cell.width, grid->cell.height};
			else if (auto pop = op.get<ir::Anchored>())
			{
				auto box = pop->bounds();
				p = {box.width, box.height};
			}
			else if (auto f = op.get<ir::Frame>())
			{
				p.width = f->width.offer(p.width);
				p.height = f->height.offer(p.height);
			}
			else if (auto pad = op.get<EdgeInsets>())
			{
				if (p.width) p.width = std::max(0., *p.width - pad->leading - pad->trailing);
				if (p.height) p.height = std::max(0., *p.height - pad->top - pad->bottom);
			}
			return p;
		}

		bool valid(double v)
		{
			return v >= 0 && std::isfinite(v);
		}

		struct Measure
		{
			ir::Dimensions const& out;
			ir::Dimensions const* prior;
			std::function<Size(std::size_t)> const& child_size;
			ir::Body const& body;
			Metrics& metrics;

			template <class F>
			void children(std::size_t parent, F visit)
			{
				for (auto i = parent + 1; i < body[parent].end; i = body[i].end)
				{
					auto op = body[i].op;
					if (auto range = op.get<ir::Mount>(); range && range->count != 1)
					{
						for (auto j = range->index; j < range->index + range->count; ++j)
							visit(child_size(j), metrics.offsets[j], false);
					}
					else
					{
						auto& box = metrics.boxes[i];
						visit(box.size, box.offset, op.get<ir::Space>() != nullptr);
					}
				}
			}

			Size stack(std::size_t parent, auto style, bool horizontal, Proposal p)
			{
				double run = 0, cross = 0;
				std::size_t count = 0, flexible = 0;
				children(parent,
					[&](Size size, Point&, bool spacer)
					{
						run += horizontal ? size.width : size.height;
						cross = std::max(cross, horizontal ? size.height : size.width);
						if (spacer) ++flexible;
						++count;
					});
				if (!count) return {};
				run += style.spacing * (count - 1);
				// Inset scroll views cap the entire column. The middle viewport can
				// shrink without proposing a new width or remeasuring its content.
				if (auto column = body[parent].op.get<ir::Column>(); column && column->scroll_limit)
				{
					auto port = body[parent + 1].end;
					auto& height = metrics.boxes[port].size.height;
					auto shrink = std::clamp(run - *column->scroll_limit, 0., height);
					height -= shrink;
					run -= shrink;
				}
				auto offered = horizontal ? p.width : p.height;
				auto share = (offered && flexible) ? std::max(0., *offered - run) / flexible : 0.;
				double cursor = 0;
				children(parent,
					[&](Size size, Point& offset, bool spacer)
					{
						auto side = align(style.alignment, cross - (horizontal ? size.height : size.width));
						offset = horizontal ? Point{cursor, side} : Point{side, cursor};
						cursor += (horizontal ? size.width : size.height) + style.spacing + (spacer ? share : 0);
					});
				run += share * flexible;
				return horizontal ? Size{run, cross} : Size{cross, run};
			}

			Size flow(std::size_t parent, ir::Lines const& lines, Proposal p)
			{
				bool horizontal = lines.horizontal;
				auto const& style = lines;
				auto limit = (horizontal ? p.width : p.height).value_or(std::numeric_limits<double>::infinity());
				struct Item
				{
					Point* offset;
					double extent;
				};
				std::vector<Item> line;
				double run = 0, cross = 0, longest = 0, depth = 0;
				auto finish = [&]
				{
					if (line.empty()) return;
					for (auto& item : line)
					{
						auto side = depth + style.alignment * (cross - item.extent);
						(horizontal ? item.offset->y : item.offset->x) = side;
					}
					depth += cross;
					longest = std::max(run, longest);
					run = cross = 0;
					line.clear();
				};
				children(parent,
					[&](Size size, Point& offset, bool)
					{
						auto width = horizontal ? size.width : size.height;
						auto height = horizontal ? size.height : size.width;
						// A scaled proposal and the sum of its scaled children can round
						// in opposite directions. Allow only accumulated arithmetic error.
						auto over = run + style.spacing + width - limit;
						auto slack = std::numeric_limits<double>::epsilon() * std::abs(limit) * (2 * line.size() + 3);
						if (!line.empty() && over > slack)
						{
							finish();
							depth += style.lineSpacing;
						}
						if (!line.empty()) run += style.spacing;
						(horizontal ? offset.x : offset.y) = run;
						line.push_back({&offset, height});
						cross = std::max(cross, height);
						run += width;
					});
				finish();
				return horizontal ? Size{longest, depth} : Size{depth, longest};
			}

			Result<Size> measure(std::size_t i, Proposal p, bool splice = false)
			{
				auto const& node = body[i];
				auto const& op = node.op;
				if (auto range = op.get<ir::Mount>())
				{
					if (!range->count) return Size{};
					if (range->count == 1) return child_size(range->index);
					if (metrics.offsets.empty()) metrics.offsets.resize(out.program->children.size());
					if (splice) return Size{};
					// A collection in a single-content slot has an implicit vertical layout.
					Size size;
					for (auto j = range->index; j < range->index + range->count; ++j)
					{
						metrics.offsets[j] = {0, size.height};
						size.height += child_size(j).height;
						size.width = std::max(size.width, child_size(j).width);
					}
					return size;
				}
				if (auto label = op.label())
				{
					auto style = label->style;
					if (!out.fonts || style.family >= out.fonts->size()) return fail(Errc::font, "text family");
					auto slot = body.code[i].label;
					auto& result = metrics.labels[slot];
					auto previous = prior && prior->program->body->code.data() == body.code.data() ?
					                    (*prior->program->body)[i].op.label() :
					                    nullptr;
					auto old = previous ? &prior->metrics->labels[slot] : nullptr;
					// A natural, unwrapped line has the same glyphs at every width
					// that still fits. A fitted or truncated run proves no such bound.
					if (previous && prior->fonts == out.fonts && ir::same_text_metrics(*previous, *label) &&
						(old->width == p.width ||
							(!style.wrap && style.minimum_scale == 1 && style.truncation == TruncationMode::none) ||
							(old->natural && (!p.width || old->text->width <= *p.width))))
					{
						result.text = old->text;
						result.natural = old->natural;
					}
					else
					{
						double wrap = std::numeric_limits<double>::infinity();
						if (style.wrap && p.width) wrap = std::max(1., *p.width);
						paint::Typography font{
							(*out.fonts)[style.family], style.size, wrap, alignmentFraction(style.alignment)};
						auto text = paint::shape(label->text, font);
						if (!text) return std::unexpected(text.error());
						result.natural = !style.wrap;
						if (!style.wrap && style.minimum_scale < 1 && p.width && *p.width > 0 &&
							(*text)->width > *p.width)
						{
							auto scale = std::max(style.minimum_scale, *p.width / (*text)->width);
							result.natural = false;
							font.size *= scale;
							text = paint::shape(label->text, font);
							if (!text) return std::unexpected(text.error());
						}
						if (!style.wrap && style.truncation == TruncationMode::tail && p.width &&
							(*text)->width > *p.width && (*text)->lines.size() == 1 && !op.get<ir::Field>())
						{
							text = truncate_tail(label->text, *text, font, *p.width);
							result.natural = false;
							if (!text) return std::unexpected(text.error());
						}
						result.text = std::move(*text);
					}
					result.width = p.width;
					if (auto field = op.get<ir::Field>())
					{
						auto width = p.width.value_or(result.text->width + 1);
						if (auto& fit = field->fit)
						{
							if (!(fit->minimum >= 0 && fit->maximum >= fit->minimum && fit->extra >= 0))
								return fail(Errc::invalid, "text field width");
							width = std::clamp(result.text->width + 1 + fit->extra, fit->minimum, fit->maximum);
						}
						return Size{width, p.height.value_or(result.text->height)};
					}
					return Size{result.text->width, result.text->height};
				}
				if (auto drawing = op.get<ir::Drawing>()) return drawing->size;
				if (auto picture = op.get<ir::Picture>())
				{
					if (picture->sizing != ir::Picture::Sizing::intrinsic)
						return Size{p.width.value_or(0), p.height.value_or(0)};
					if (!picture->image) return Size{};
					return Size{picture->image->width() * picture->intrinsicScale,
						picture->image->height() * picture->intrinsicScale};
				}
				if (op.get<ir::Fill>() || op.get<ir::Vector>()) return Size{p.width.value_or(0), p.height.value_or(0)};
				if (auto gap = op.get<ir::Space>()) return Size{gap->minimum, gap->minimum};
				auto inner = propose(node, p);
				bool many = op.get<ir::Lines>() || op.get<ir::Row>() || op.get<ir::Column>() || op.get<ir::Matrix>() ||
				            op.get<ir::Layers>();
				for (auto j = i + 1; j < node.end; j = body[j].end)
				{
					auto result = measure(j, inner, many);
					if (!result) return result;
					if (!valid(result->width) || !valid(result->height)) return fail(Errc::invalid, "child extent");
					metrics.boxes[j].size = *result;
				}
				if (auto allocation = op.get<ir::Arrangement>())
				{
					for (auto j = i + 1; j < node.end; ++j)
						metrics.boxes[j].offset = allocation->origins[body[j].op.get<ir::Mount>()->index];
					return allocation->size;
				}
				if (auto layer = op.get<ir::Decoration>())
				{
					auto size = metrics.boxes[i + 1].size;
					auto& decoration = metrics.boxes[i + 2];
					decoration.offset = align(layer->alignment, size, decoration.size);
					return size;
				}
				if (auto lines = op.get<ir::Lines>()) return flow(i, *lines, p);
				if (auto row = op.get<ir::Row>()) return stack(i, row->style, true, p);
				if (auto column = op.get<ir::Column>()) return stack(i, column->style, false, p);
				if (auto grid = op.get<ir::Matrix>())
				{
					auto dx = grid->cell.width + grid->gap.width;
					auto dy = grid->cell.height + grid->gap.height;
					std::size_t count = 0;
					children(i,
						[&](Size, Point& offset, bool)
						{
							offset = {(count % grid->columns) * dx, (count / grid->columns) * dy};
							++count;
						});
					auto rows = count / grid->columns + (count % grid->columns != 0);
					return Size{dx * grid->columns - grid->gap.width, rows ? rows * dy - grid->gap.height : 0.};
				}
				if (auto port = op.get<ir::Viewport>())
				{
					double height = port->area->viewport.height;
					using enum ir::Viewport::Sizing;
					bool capped = port->sizing == bounded || port->sizing == overflow;
					if (capped && p.height) height = std::min(height, *p.height);
					if (capped || port->sizing == intrinsic)
						height = std::min(height, metrics.boxes[i + 1].size.height);
					return Size{port->area->viewport.width + port->area->track.width, height};
				}
				if (auto layers = op.get<ir::Layers>())
				{
					Size size;
					children(i,
						[&](Size child, Point&, bool)
						{
							size.width = std::max(size.width, child.width);
							size.height = std::max(size.height, child.height);
						});
					children(
						i, [&](Size child, Point& offset, bool) { offset = align(layers->alignment, size, child); });
					return size;
				}
				if (node.end == i + 1) return Size{};
				auto& child = metrics.boxes[i + 1];
				if (auto pop = op.get<ir::Anchored>())
				{
					auto bounds = pop->bounds();
					auto r = pop->placement.resolve(bounds, child.size);
					// Intrinsic content cannot shrink like a scrolling popover. If
					// neither side fits, cover the anchor rather than lose a row.
					child.offset = {r.x, std::min(r.y, std::max(bounds.y, bounds.bottom() - child.size.height))};
					return pop->area;
				}
				if (auto placement = op.get<ir::Position>())
				{
					auto& [center, area] = *placement;
					auto place = [](double target, double extent, double available)
					{
						return std::clamp(target - extent * .5, 0., std::max(available - extent, 0.));
					};
					child.offset = {
						place(center.x, child.size.width, area.width), place(center.y, child.size.height, area.height)};
					return area;
				}
				if (auto reveal = op.get<ir::Reveal>())
				{
					auto h = child.size.height * reveal->amount;
					child.offset = {0, (h - child.size.height) * alignmentFraction(reveal->edge)};
					return Size{child.size.width, h};
				}
				if (auto f = op.get<ir::Frame>())
				{
					auto valid_axis = [](ir::Frame::Axis axis)
					{
						return valid(axis.minimum) && axis.minimum <= axis.maximum;
					};
					if (!valid_axis(f->width) || !valid_axis(f->height)) return fail(Errc::invalid, "frame bounds");
					Size size{f->width.fit(child.size.width), f->height.fit(child.size.height)};
					child.offset = align(f->alignment, size, child.size);
					return size;
				}
				if (auto pad = op.get<EdgeInsets>())
				{
					child.offset = {pad->leading, pad->top};
					return Size{
						child.size.width + pad->leading + pad->trailing, child.size.height + pad->top + pad->bottom};
				}
				return child.size;
			}
		};

	} // namespace

	// Structural proposals flow down before any child measurements are available.
	// A whole set of ready siblings belongs to one batch, not one task per label.
	void proposals(ir::Body const& body, Proposal root, std::span<Proposal> slots)
	{
		auto visit = [&](this auto const& self, std::size_t first, std::size_t end, Proposal p) -> void
		{
			for (auto i = first; i < end; i = body.constraints[i].end)
			{
				auto step = body.constraints[i];
				auto node = body[step.instruction];
				if (auto child = node.op.get<ir::Mount>())
				{
					if (child->count) std::fill_n(slots.begin() + child->index, child->count, p);
				}
				else
				{
					self(i + 1, step.end, propose(node, p));
				}
			}
		};
		if (auto layout = body[0].op.get<ir::Arrangement>())
		{
			for (std::size_t i = 0; i < layout->measured.size(); ++i) slots[i] = layout->measured[i]->proposal;
			slots.back() = layout->remainder;
		}
		else visit(0, body.constraints.size(), root);
	}

	Status measure_node(
		ir::Dimensions& node, ir::Dimensions const* prior, std::function<Size(std::size_t)> const& child_size)
	{
		auto& body = *node.program->body;
		auto metrics = std::make_shared<Metrics>();
		metrics->boxes.resize(body.size());
		metrics->labels.resize(body.label_count);
		auto size = Measure{node, prior, child_size, body, *metrics}.measure(0, node.proposal);
		if (!size) return std::unexpected(size.error());
		if (!valid(size->width) || !valid(size->height)) return fail(Errc::invalid, "component extent");
		node.size = metrics->boxes[0].size = *size;
		node.metrics = std::move(metrics);
		return {};
	}

	// Resolve just the prerequisite cone. No paint, input publication, lazy
	// expansion or worker dispatch here. The graph consumes the same metrics.
	Result<ir::Measured> measure_prefix(ir::Snapshot tree, Proposal proposal, Fonts fonts, ir::Measured old)
	{
		if ((proposal.width && !valid(*proposal.width)) || (proposal.height && !valid(*proposal.height)))
			return fail(Errc::invalid, "layout proposal");
		if (old && old->program->identity != tree->identity) old.reset();
		if (old && old->program == tree && old->fonts == fonts && tree->reads.accepts(old->proposal, proposal))
			return old;
		auto node = std::make_shared<ir::Prerequisite>();
		node->program = tree;
		node->proposal = proposal;
		node->fonts = fonts;
		auto& body = *tree->body;
		bool same = old && tree->reads.accepts(old->proposal, proposal) && old->fonts == fonts &&
		            old->children.size() == tree->children.size() &&
		            !(body.changes(*old->program->body) & (ir::measure | ir::place));
		if (!tree->children.empty())
		{
			auto layout = body[0].op.get<ir::Arrangement>();
			auto decoration = body[0].op.get<ir::Decoration>();
			std::vector<Proposal> slots(tree->children.size());
			proposals(body, proposal, slots);
			node->children.reserve(slots.size());
			for (std::size_t i = 0; i < slots.size(); ++i)
			{
				auto prior = old && i < old->children.size() ? old->children[i] : ir::Measured{};
				if (i == 1 && decoration)
				{
					auto primary = node->children[0]->size;
					slots[i] = {primary.width, primary.height};
				}
				auto measured = layout && i < layout->measured.size() ?
				                    Result<ir::Measured>{layout->measured[i]} :
				                    measure_prefix(tree->children[i], slots[i], fonts, prior);
				if (!measured) return std::unexpected(measured.error());
				if (same && prior->size != (*measured)->size) same = false;
				node->children.push_back(std::move(*measured));
			}
		}
		if (same)
		{
			node->metrics = old->metrics;
			node->size = old->size;
		}
		else if (auto status = measure_node(*node, old.get(), [&](std::size_t i) { return node->children[i]->size; });
			!status)
			return std::unexpected(status.error());
		return node;
	}
} // namespace retinue::ui::detail
