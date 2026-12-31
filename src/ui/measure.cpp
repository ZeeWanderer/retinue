module;

#include <algorithm>
#include <cmath>
#include <concepts>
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

		bool baseline(VerticalAlignment guide)
		{
			return guide == VerticalAlignment::firstTextBaseline || guide == VerticalAlignment::lastTextBaseline;
		}

		bool aligns_baselines(ir::Step const& node)
		{
			if (auto row = node.op.get<ir::Row>()) return baseline(row->style.alignment);
			if (auto grid = node.op.get<ir::Table>()) return baseline(grid->style.alignment);
			return false;
		}

		Proposal propose(ir::Step const& node, Proposal p)
		{
			auto const& op = node.op;
			if (auto row = op.get<ir::Row>())
			{
				p.width.reset();
				p.baselines |= baseline(row->style.alignment);
			}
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
			else if (auto port = op.get<ir::Viewport>())
			{
				p.baselines = false;
				if (port->sizing != ir::Viewport::Sizing::precomputed) p = {port->area->viewport.width, {}};
			}
			else if (auto grid = op.get<ir::Matrix>()) p = {grid->cell.width, grid->cell.height};
			else if (auto table = op.get<ir::Table>()) return {{}, {}, p.baselines || baseline(table->style.alignment)};
			else if (auto pop = op.get<ir::Anchored>())
			{
				auto box = pop->bounds();
				p = {box.width, box.height, p.baselines};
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

		struct RowHeight
		{
			VerticalAlignment alignment;
			double above{}, below{};

			double ordinate(Size size, Metrics::Baselines guides) const
			{
				if (!baseline(alignment)) return align(alignment, size.height);
				auto y = alignment == VerticalAlignment::firstTextBaseline ? guides.first : guides.last;
				return std::isfinite(y) ? y : size.height;
			}
			double include(Size size, Metrics::Baselines guides)
			{
				auto y = ordinate(size, guides);
				above = std::max(above, y);
				below = std::max(below, size.height - y);
				return y;
			}
		};

		struct GuideProjection
		{
			ir::Body const& body;
			Metrics const& metrics;
			ChildDimensions const& mounted;

			// Layout guides follow content, not decorative or paint-only offsets.
			// Stop at mounts: the proposal requested their pair.
			Metrics::Baselines guides(std::size_t i) const
			{
				auto node = body[i];
				auto op = node.op;
				if (op.get<ir::Viewport>() || op.get<ir::Matrix>()) return {};
				if (op.label())
				{
					auto& text = metrics.labels[body.code[i].label].text;
					if (!text || text->lines.empty()) return {};
					double y = 0;
					if (auto field = op.get<ir::Field>(); field && !field->label.style.wrap)
						y = field->textTop(text->lines.front(), metrics.boxes[i].size.height, text->height);
					return {y + text->lines.front().baseline, y + text->lines.back().baseline};
				}
				Metrics::Baselines result;
				if (auto mount = op.get<ir::Mount>())
				{
					auto range = mount->visible(metrics);
					if (range.count == 1) return mounted(range.index).metrics->baselines;
					for (auto j = range.index; j < range.index + range.count; ++j)
						result.include(mounted(j).metrics->baselines, metrics.offsets[j].y);
					return result;
				}
				for (auto j = i + 1; j < node.end; j = body[j].end)
				{
					result.include(guides(j), metrics.boxes[j].offset.y);
					if (op.get<ir::Decoration>()) break;
				}
				if (auto custom = op.get<ir::Guide>())
					(custom->alignment == VerticalAlignment::firstTextBaseline ? result.first : result.last) =
						custom->distance;
				return result;
			}
		};

		struct Measure
		{
			ir::Dimensions const& out;
			ir::Dimensions const* prior;
			ChildDimensions const& mounted;
			ir::Body const& body;
			Metrics& metrics;
			ResolveMount const& resolve;

			struct Slot
			{
				std::size_t index;
				FlexibleSlot const* spec;
				double capacity() const
				{
					return spec->maximum - spec->minimum;
				}
			};

			template <class F>
			void children(std::size_t parent, F visit)
			{
				for (auto i = parent + 1; i < body[parent].end; i = body[i].end)
				{
					auto op = body[i].op;
					if (auto range = op.get<ir::Mount>(); range && range->count != 1)
					{
						for (auto j = range->index; j < range->index + range->count; ++j)
						{
							auto& child = mounted(j);
							if constexpr (std::invocable<F, Size, Point&, Metrics::Baselines>)
								visit(child.size, metrics.offsets[j], child.metrics->baselines);
							else visit(child.size, metrics.offsets[j], false);
						}
					}
					else
					{
						auto& box = metrics.boxes[i];
						if constexpr (std::invocable<F, Size, Point&, Metrics::Baselines>)
							visit(box.size, box.offset, GuideProjection{body, metrics, mounted}.guides(i));
						else visit(box.size, box.offset, op.get<ir::Space>() != nullptr);
					}
				}
			}

			Result<Size> stack(std::size_t parent, auto style, bool horizontal, Proposal p, std::vector<Slot>& slots)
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
				auto offered = horizontal ? p.width : p.height;
				if (!slots.empty())
				{
					// Minima are already in run. Saturate short slots first within
					// each tier so their unused share goes to peers, then lower tiers.
					std::sort(slots.begin(), slots.end(),
						[](Slot a, Slot b)
						{
							if (a.spec->layoutPriority != b.spec->layoutPriority)
								return a.spec->layoutPriority > b.spec->layoutPriority;
							return a.capacity() < b.capacity();
						});
					std::size_t end = 0;
					for (std::size_t k = 0; k < slots.size(); ++k)
					{
						auto slot = slots[k];
						while (end < slots.size() && slots[end].spec->layoutPriority == slot.spec->layoutPriority)
							++end;
						auto extra = std::min(slot.capacity(), std::max(0., *offered - run) / (end - k));
						run += extra;
						auto extent = slot.spec->minimum + extra;
						auto proposal = propose(body[parent], p);
						(horizontal ? proposal.width : proposal.height) = extent;
						auto child = slot.index + 1;
						auto size = measure(child, proposal);
						if (!size) return std::unexpected(size.error());
						if (!valid(size->width) || !valid(size->height)) return fail(Errc::invalid, "slot extent");
						auto& box = metrics.boxes[slot.index].size;
						box = *size;
						(horizontal ? box.width : box.height) = extent;
						metrics.boxes[child] = {*size, align(slot.spec->alignment, box, *size)};
						cross = std::max(cross, horizontal ? box.height : box.width);
					}
				}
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
				if (auto row = body[parent].op.get<ir::Row>(); row && baseline(row->style.alignment))
				{
					RowHeight line{row->style.alignment};
					Metrics::Baselines aligned;
					children(parent,
						[&](Size size, Point& offset, Metrics::Baselines guides)
						{
							offset.y = -line.include(size, guides);
							if (parent == 0) aligned.include(guides, offset.y);
						});
					children(parent, [&](Size, Point& offset, bool) { offset.y += line.above; });
					if (parent == 0) metrics.baselines.include(aligned, line.above);
					cross = line.above + line.below;
				}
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

			Result<Size> table(std::size_t i, ir::Table const& grid, Proposal p)
			{
				auto range = *body[i + 1].op.get<ir::Mount>();
				if (!range.count) return Size{};
				auto& style = grid.style;
				if (!valid(style.horizontalSpacing) || !valid(style.verticalSpacing))
					return fail(Errc::invalid, "grid spacing");
				if (metrics.offsets.empty()) metrics.offsets.resize(out.program->children.size());
				auto flex = p.width ? style.flexibleColumn : std::nullopt;
				auto cell = propose(body[i], p);
				bool align_text = baseline(style.alignment);
				std::vector<double> widths;
				std::size_t first = 0;
				for (auto end : grid.ends)
				{
					if (widths.size() < end - first) widths.resize(end - first);
					for (auto j = first; j < end; ++j)
					{
						auto column = j - first;
						if (flex == column) continue;
						auto index = range.index + j;
						if (resolve)
							if (auto status = resolve(index, cell); !status) return std::unexpected(status.error());
						widths[column] = std::max(widths[column], mounted(index).size.width);
					}
					first = end;
				}
				double width = (widths.size() - 1) * style.horizontalSpacing;
				for (auto track : widths) width += track;
				if (flex && *flex < widths.size())
				{
					widths[*flex] = std::max(0., *p.width - width);
					width += widths[*flex];
				}
				// Resolve only the cells whose width depends on the joined tracks.
				double y = 0;
				first = 0;
				for (auto end : grid.ends)
				{
					if (first) y += style.verticalSpacing;
					if (resolve && flex && *flex < end - first)
					{
						cell.width = widths[*flex];
						auto status = resolve(range.index + first + *flex, cell);
						if (!status) return std::unexpected(status.error());
					}
					RowHeight line{style.alignment};
					double x = 0;
					for (auto j = first; j < end; ++j)
					{
						auto column = j - first;
						auto index = range.index + j;
						auto& child = mounted(index);
						auto alignment =
							column < style.columns.size() ? style.columns[column] : HorizontalAlignment::center;
						auto guides = align_text ? child.metrics->baselines : Metrics::Baselines{};
						auto& offset = range.count == 1 ? metrics.boxes[i + 1].offset : metrics.offsets[index];
						offset = {x + align(alignment, widths[column] - child.size.width),
							y - line.include(child.size, guides)};
						x += widths[column] + style.horizontalSpacing;
					}
					for (auto j = first; j < end; ++j)
					{
						auto index = range.index + j;
						auto& offset = range.count == 1 ? metrics.boxes[i + 1].offset : metrics.offsets[index];
						offset.y += line.above;
						if (i == 0 && align_text)
							metrics.baselines.include(mounted(index).metrics->baselines, offset.y);
					}
					y += line.above + line.below;
					first = end;
				}
				return Size{width, y};
			}

			Result<Size> measure(std::size_t i, Proposal p, bool splice = false)
			{
				auto const& node = body[i];
				auto const& op = node.op;
				if (auto range = op.get<ir::Mount>())
				{
					if (!range->count) return Size{};
					if (resolve)
						for (auto j = range->index; j < range->index + range->count; ++j)
							if (auto status = resolve(j, p); !status) return std::unexpected(status.error());
					if (range->count == 1) return mounted(range->index).size;
					if (metrics.offsets.empty()) metrics.offsets.resize(out.program->children.size());
					if (splice) return Size{};
					// A collection in a single-content slot has an implicit vertical layout.
					Size size;
					for (auto j = range->index; j < range->index + range->count; ++j)
					{
						metrics.offsets[j] = {0, size.height};
						auto extent = mounted(j).size;
						size.height += extent.height;
						size.width = std::max(size.width, extent.width);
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
				if (auto guide = op.get<ir::Guide>();
					guide && (!baseline(guide->alignment) || !std::isfinite(guide->distance)))
					return fail(Errc::invalid, "text baseline guide");
				if (auto grid = op.get<ir::Table>()) return table(i, *grid, p);
				if (auto fit = op.get<ir::Fit>())
				{
					auto count = out.program->children.size();
					if (count > 1) metrics.offsets.resize(count);
					for (std::size_t j = 0; j < count; ++j)
					{
						auto size = mounted(j).size;
						if (j + 1 < count &&
							((fit->axis != Axis::vertical && p.width && size.width > *p.width) ||
								(fit->axis != Axis::horizontal && p.height && size.height > *p.height)))
							continue;
						metrics.selected = j;
						return size;
					}
					return Size{};
				}
				auto inner = propose(node, p);
				auto row = op.get<ir::Row>();
				auto column = op.get<ir::Column>();
				bool many = op.get<ir::Lines>() || row || column || op.get<ir::Matrix>() || op.get<ir::Layers>();
				std::vector<Slot> slots;
				for (auto j = i + 1; j < node.end; j = body[j].end)
				{
					if (auto slot = body[j].op.get<FlexibleSlot>(); slot && ((row && p.width) || (column && p.height)))
					{
						if (!valid(slot->minimum) || !(slot->maximum >= slot->minimum) ||
							!std::isfinite(slot->layoutPriority))
							return fail(Errc::invalid, "flexible slot");
						auto& size = metrics.boxes[j].size;
						(row ? size.width : size.height) = slot->minimum;
						slots.push_back({j, slot});
						continue;
					}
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
				if (row) return stack(i, row->style, true, p, slots);
				if (column) return stack(i, column->style, false, p, slots);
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
	// Deferred offers may depend on any sibling (including other flexible
	// cells). Prove the entire negotiation unchanged, pruning shared subtrees.
	bool same_geometry(ir::Snapshot const& tree, ir::Snapshot const& old)
	{
		if (tree == old) return true;
		if (tree->identity != old->identity || tree->children.size() != old->children.size() ||
			(tree->difference(*old).mask & (ir::measure | ir::place | ir::mounts)))
			return false;
		for (std::size_t i = 0; i < tree->children.size(); ++i)
			if (!same_geometry(tree->children[i], old->children[i])) return false;
		return true;
	}

	std::vector<bool> proposals(ir::Body const& body, Proposal root, std::span<Proposal> slots)
	{
		std::vector<bool> deferred;
		auto visit = [&](this auto const& self, std::size_t first, std::size_t end, Proposal p, bool late) -> void
		{
			for (auto i = first; i < end; i = body.constraints[i].end)
			{
				auto step = body.constraints[i];
				auto node = body[step.instruction];
				if (auto child = node.op.get<ir::Mount>())
				{
					if (!child->count) continue;
					std::fill_n(slots.begin() + child->index, child->count, p);
					if (late)
					{
						if (deferred.empty()) deferred.resize(slots.size());
						std::fill_n(deferred.begin() + child->index, child->count, true);
					}
				}
				else if (auto grid = node.op.get<ir::Table>(); grid && !late && p.width && grid->style.flexibleColumn)
				{
					auto range = *body[step.instruction + 1].op.get<ir::Mount>();
					std::fill_n(slots.begin() + range.index, range.count, propose(node, p));
					auto flexible = *grid->style.flexibleColumn;
					std::size_t start = 0;
					for (auto end : grid->ends)
					{
						if (flexible < end - start)
						{
							if (deferred.empty()) deferred.resize(slots.size());
							deferred[range.index + start + flexible] = true;
						}
						start = end;
					}
				}
				else
				{
					self(i + 1, step.end, propose(node, p), late || node.op.get<FlexibleSlot>());
				}
			}
		};
		if (auto layout = body[0].op.get<ir::Arrangement>())
		{
			for (std::size_t i = 0; i < layout->measured.size(); ++i) slots[i] = layout->measured[i]->proposal;
			slots.back() = layout->remainder;
			for (auto& slot : slots) slot.baselines = root.baselines;
		}
		else if (auto fit = body[0].op.get<ir::Fit>(); fit && !slots.empty())
		{
			Proposal ideal = root;
			if (fit->axis != Axis::vertical) ideal.width.reset();
			if (fit->axis != Axis::horizontal) ideal.height.reset();
			std::fill(slots.begin(), slots.end() - 1, ideal);
			slots.back() = root;
		}
		else visit(0, body.constraints.size(), root, false);
		return deferred;
	}

	Status measure_node(
		ir::Dimensions& node, ir::Dimensions const* prior, ChildDimensions const& mounted, ResolveMount const& resolve)
	{
		auto& body = *node.program->body;
		auto metrics = std::make_shared<Metrics>();
		metrics->boxes.resize(body.size());
		metrics->labels.resize(body.label_count);
		Measure solver{node, prior, mounted, body, *metrics, resolve};
		auto size = solver.measure(0, node.proposal);
		if (!size) return std::unexpected(size.error());
		if (!valid(size->width) || !valid(size->height)) return fail(Errc::invalid, "component extent");
		node.size = metrics->boxes[0].size = *size;
		// Root rows and grids already collected the pair while aligning their children.
		if (node.proposal.baselines && !aligns_baselines(body[0]))
			metrics->baselines = GuideProjection{body, *metrics, mounted}.guides(0);
		node.metrics = std::move(metrics);
		return {};
	}

	void reuse_measurement(ir::Dimensions& node, ir::Dimensions const& source, ChildDimensions const& mounted)
	{
		node.size = source.size;
		node.metrics = source.metrics;
		if (node.proposal.baselines == source.proposal.baselines) return;
		auto& body = *node.program->body;
		if (aligns_baselines(body[0])) return;
		// An enclosing reader can appear after a fitting prefix was measured.
		// Project the existing boxes and shaped runs, leaving the prerequisite immutable.
		Metrics::Baselines guides;
		if (node.proposal.baselines) guides = GuideProjection{body, *source.metrics, mounted}.guides(0);
		if (guides == source.metrics->baselines) return;
		auto metrics = std::make_shared<Metrics>(*source.metrics);
		metrics->baselines = guides;
		node.metrics = std::move(metrics);
	}

	// Resolve just the prerequisite cone. No paint, input publication, lazy
	// expansion or worker dispatch here. The graph consumes the same metrics.
	Result<ir::Measured> measure_prefix(ir::Snapshot tree, Proposal proposal, Fonts fonts, ir::Measured old)
	{
		if ((proposal.width && !valid(*proposal.width)) || (proposal.height && !valid(*proposal.height)))
			return fail(Errc::invalid, "layout proposal");
		if (old && old->program->identity != tree->identity) old.reset();
		if (old && old->program == tree && old->fonts == fonts && old->proposal.baselines == proposal.baselines &&
			tree->reads.accepts(old->proposal, proposal))
			return old;
		auto node = std::make_shared<ir::Prerequisite>();
		node->program = tree;
		node->proposal = proposal;
		node->fonts = fonts;
		auto& body = *tree->body;
		bool same = old && tree->reads.accepts(old->proposal, proposal) && old->fonts == fonts &&
		            old->children.size() == tree->children.size() &&
		            !(tree->difference(*old->program).mask & (ir::measure | ir::place));
		ResolveMount resolve;
		if (!tree->children.empty())
		{
			auto layout = body[0].op.get<ir::Arrangement>();
			auto decoration = body[0].op.get<ir::Decoration>();
			std::vector<Proposal> slots(tree->children.size());
			auto deferred = proposals(body, proposal, slots);
			reuse_offers(tree, proposal, fonts, old, slots, deferred);
			node->children.resize(slots.size());
			if (!deferred.empty())
			{
				same = false;
				resolve = [&](std::size_t i, Proposal p) -> Status
				{
					if (node->children[i]) return {};
					auto prior = old && i < old->children.size() ? old->children[i] : ir::Measured{};
					auto result = measure_prefix(tree->children[i], p, fonts, prior);
					if (!result) return std::unexpected(result.error());
					node->children[i] = std::move(*result);
					return {};
				};
			}
			for (std::size_t i = 0; i < slots.size(); ++i)
			{
				if (!deferred.empty() && deferred[i]) continue;
				auto prior = old && i < old->children.size() ? old->children[i] : ir::Measured{};
				if (i == 1 && decoration)
				{
					auto primary = node->children[0]->size;
					slots[i] = {primary.width, primary.height};
				}
				auto prepared = layout && i < layout->measured.size() ? layout->measured[i] : nullptr;
				auto measured = measure_prefix(
					tree->children[i], slots[i], prepared ? prepared->fonts : fonts, prepared ? prepared : prior);
				if (!measured) return std::unexpected(measured.error());
				if (same && !same_measurement(*prior, **measured)) same = false;
				node->children[i] = std::move(*measured);
			}
		}
		auto mounted = [&](std::size_t i) -> ir::Dimensions const&
		{
			return *node->children[i];
		};
		if (same) reuse_measurement(*node, *old, mounted);
		else if (auto status = measure_node(*node, old.get(), mounted, resolve); !status)
			return std::unexpected(status.error());
		return node;
	}
} // namespace retinue::ui::detail
