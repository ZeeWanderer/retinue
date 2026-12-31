module;

#include <algorithm>
#include <atomic>
#include <optional>
#include <span>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <utility>
#include <variant>
#include <blend2d/retinue_executor.h>

module retinue.raster;
import :compiler_p;
import :products_p;
import :stamps_p;
import :coverage_p;
import retinue.compute;

namespace retinue::paint
{
	namespace
	{

		struct RasterHost
		{
			compute::Team& team;
			detail::StampTrial* stamps;

			static void dispatch(
				void* owner, std::uint32_t count, BLRetinueLane prepare, BLRetinueLane paint, void* batch) noexcept
			{
				auto& host = *static_cast<RasterHost*>(owner);
				auto pending = host.stamps ? host.stamps->take_pending() : std::span<detail::FrameStamp>{};
				// Even a batch consisting entirely of blits can have source
				// dependencies. Otherwise share the existing geometry join.
				if (prepare || !pending.empty())
				{
					auto lanes = prepare ? count : std::min(count, unsigned(pending.size()));
					host.team.lanes(lanes,
						[=](unsigned i) noexcept
						{
							for (auto n = i; n < pending.size(); n += lanes) pending[n].prepare();
							if (prepare) prepare(batch, i);
						});
				}
				host.team.lanes(count, [=](unsigned i) noexcept { paint(batch, i); });
			}
		};

		BLRect rect(Rect r)
		{
			return {r.x, r.y, r.width, r.height};
		}

		BLResult draw(BLContext& ctx, Shape const& shape, Rect r, Color paint)
		{
			BLRgba32 color(paint.argb);
			if (shape.stroke)
			{
				BL_PROPAGATE(ctx.set_stroke_width(float(shape.stroke)));
				if (shape.radius)
					BL_PROPAGATE(ctx.stroke_round_rect(BLRoundRect(rect(r), shape.radius, shape.radius), color));
				else BL_PROPAGATE(ctx.stroke_rect(rect(r), color));
			}
			else if (shape.radius)
			{
				BL_PROPAGATE(ctx.fill_round_rect(rect(r), shape.radius, shape.radius, color));
			}
			else
			{
				BL_PROPAGATE(ctx.fill_rect(rect(r), color));
			}
			return BL_SUCCESS;
		}

		constexpr int stamp_extent = 72;

		// Discard only whole device translations. Use the key's precision
		// for the footprint too: an extra ULP must not add a row to a stamp.
		std::optional<BLRectI> place_stamp(detail::StampKey& key, Rect crop, double scale)
		{
			constexpr auto units = detail::StampKey::phase_units;
			auto precision = scale * units;
			auto device = [=](double edge)
			{
				return std::nearbyint(edge * precision) / units;
			};
			auto bounds = key.rect.expand(key.stroke / 2);
			auto x = std::floor(device(bounds.x)), y = std::floor(device(bounds.y));
			auto right = std::ceil(device(bounds.right())), bottom = std::ceil(device(bounds.bottom()));
			// A fractional crop would mask the edge twice on replay.
			if (crop.x * scale > x || crop.y * scale > y || crop.right() * scale < right ||
				crop.bottom() * scale < bottom)
				return std::nullopt;
			key.rect.x = std::nearbyint(key.rect.x * precision) - x * units;
			key.rect.y = std::nearbyint(key.rect.y * precision) - y * units;
			return BLRectI(int(x), int(y), int(right - x), int(bottom - y));
		}

		// Straight ramps and radial corners must partition whole pixels.
		// Two fractional clips on a shared edge would apply source-over twice.
		BLRect inset_center(Rect r, double radius, double scale)
		{
			auto split = [=](double value)
			{
				return std::round(value * scale);
			};
			auto x = split(r.x + radius), y = split(r.y + radius);
			return {x, y, split(r.right() - radius) - x, split(r.bottom() - radius) - y};
		}

		BLResult inset_corners(
			BLContext& ctx, Rect r, double radius, double scale, BLRect center, BLGradientStop const (&stops)[9])
		{
			double left = r.x + radius, right = r.right() - radius;
			double top = r.y + radius, bottom = r.bottom() - radius;
			double x0 = center.x / scale, x1 = (center.x + center.w) / scale;
			double y0 = center.y / scale, y1 = (center.y + center.h) / scale;
			BLGradient corner;
			BL_PROPAGATE(
				corner.create(BLRadialGradientValues(left, top, left, top, radius), BL_EXTEND_MODE_PAD, stops, 9));
			for (bool lower : {false, true})
				for (bool trailing : {false, true})
				{
					double x = trailing ? right : left, y = lower ? bottom : top;
					BL_PROPAGATE(corner.set_values(BLRadialGradientValues(x, y, x, y, radius)));
					BL_PROPAGATE(ctx.save());
					BL_PROPAGATE(ctx.clip_to_rect(trailing ? x1 : r.x, lower ? y1 : r.y,
						trailing ? r.right() - x1 : x0 - r.x, lower ? r.bottom() - y1 : y0 - r.y));
					BL_PROPAGATE(ctx.fill_circle(BLCircle(x, y, radius), corner));
					BL_PROPAGATE(ctx.restore());
				}
			return BL_SUCCESS;
		}

		BLResult rounded_inset(BLContext& ctx, Rect r, InnerShadow const& shadow, double scale,
			BLGradientStop const (&stops)[9], detail::StampTrial* stamps, Rect crop)
		{
			auto radius = shadow.radius;
			auto center = inset_center(r, radius, scale);
			double left = r.x + radius, right = r.right() - radius;
			double top = r.y + radius, bottom = r.bottom() - radius;
			double x0 = center.x / scale, x1 = (center.x + center.w) / scale;
			double y0 = center.y / scale, y1 = (center.y + center.h) / scale;
			BLGradient ramp;
			BL_PROPAGATE(ramp.create(BLLinearGradientValues(left, 0, r.x, 0), BL_EXTEND_MODE_PAD, stops, 9));
			if (y1 > y0)
			{
				BL_PROPAGATE(ctx.fill_rect(BLRect(r.x, y0, x0 - r.x, y1 - y0), ramp));
				BL_PROPAGATE(ramp.set_values(BLLinearGradientValues(right, 0, r.right(), 0)));
				BL_PROPAGATE(ctx.fill_rect(BLRect(x1, y0, r.right() - x1, y1 - y0), ramp));
			}
			if (x1 > x0)
			{
				BL_PROPAGATE(ramp.set_values(BLLinearGradientValues(0, top, 0, r.y)));
				BL_PROPAGATE(ctx.fill_rect(BLRect(x0, r.y, x1 - x0, y0 - r.y), ramp));
				BL_PROPAGATE(ramp.set_values(BLLinearGradientValues(0, bottom, 0, r.bottom())));
				BL_PROPAGATE(ctx.fill_rect(BLRect(x0, y1, x1 - x0, r.bottom() - y1), ramp));
			}

			auto direct = [&]
			{
				return inset_corners(ctx, r, radius, scale, center, stops);
			};
			if (!stamps || center.w <= 2 || center.h <= 2) return direct();

			// Remove whole pixels of straight edge, keeping a gap so that
			// the opposite arcs cannot meet or alias a circular shadow.
			detail::StampKey key{r, shadow.color, radius, 0, shadow.blur, shadow.spread};
			auto placed = place_stamp(key, crop, scale);
			if (!placed) return direct();
			auto [x, y, width, height] = *placed;
			int dx = int(center.w) - 2, dy = int(center.h) - 2;
			width -= dx;
			height -= dy;
			if (width > stamp_extent || height > stamp_extent) return direct();
			key.rect.width -= dx / scale;
			key.rect.height -= dy / scale;
			auto cut = inset_center(key.placement(scale), radius, scale);
			// Near half a pixel the local reconstruction can round to the
			// other side of a join. Never stretch or drop a row at a seam.
			if (cut.x != center.x - x || cut.y != center.y - y || cut.w != 2 || cut.h != 2) return direct();
			auto stamp =
				stamps->sample(key, shadow.site, width, height, false, scale, [=](BLContext& target, Rect box, Color)
					{ return inset_corners(target, box, radius, scale, cut, stops); });
			if (!stamp) return direct();
			if (scale != 1)
			{
				BL_PROPAGATE(ctx.save());
				BL_PROPAGATE(ctx.reset_transform());
			}
			for (bool lower : {false, true})
				for (bool trailing : {false, true})
				{
					int sx = trailing ? int(cut.x + cut.w) : 0, sy = lower ? int(cut.y + cut.h) : 0;
					BLPointI at{x + sx + (trailing ? dx : 0), y + sy + (lower ? dy : 0)};
					BLRectI area{sx, sy, trailing ? width - sx : int(cut.x), lower ? height - sy : int(cut.y)};
					BL_PROPAGATE(ctx.blit_image(at, *stamp, area));
				}
			return scale == 1 ? BL_SUCCESS : ctx.restore();
		}

		BLResult draw(BLContext& ctx, InnerShadow const& shadow, Point origin, Rect clip, double scale,
			detail::StampTrial* stamps = nullptr, Rect crop = {})
		{
			auto r = shadow.rect.offset(origin);
			if (r.intersect(clip).empty()) return BL_SUCCESS;
			auto sigma = shadow.blur / 2;
			auto extent = std::min({shadow.spread + 3 * sigma, r.width / 2, r.height / 2});
			auto color = [&](double depth)
			{
				auto distance = depth - shadow.spread;
				double opacity = sigma > 0 ? .5 * std::erfc(distance / (std::sqrt(2.) * sigma)) : double(distance < 0);
				auto alpha = std::uint32_t(std::round((shadow.color.argb >> 24) * opacity));
				return BLRgba32((alpha << 24) | (shadow.color.argb & 0xffffff));
			};
			// A circular inset is a radial ramp, not an offscreen blur or a stack of strokes.
			if (sigma > 0 && r.width == r.height && shadow.radius == r.width / 2)
			{
				auto x = r.x + shadow.radius, y = r.y + shadow.radius;
				BLGradient gradient;
				BL_PROPAGATE(gradient.create(BLRadialGradientValues(x, y, x, y, shadow.radius)));
				for (int i = 8; i >= 0; --i)
				{
					auto depth = i * extent / 8;
					BL_PROPAGATE(gradient.add_stop(1 - depth / shadow.radius, color(depth)));
				}
				return ctx.fill_circle(BLCircle(x, y, shadow.radius), gradient);
			}
			// Bound the number of contour samples even for very large shadows.
			auto bands = int(std::clamp(std::ceil(extent), 1., 32.));
			// A wide soft inset can replace many strokes with eight patches
			// when the falloff ends inside the arc. Keep steep or oversized
			// profiles on contours: a short ramp would spread a hard edge or
			// fill a large transparent interior.
			if (bands > 8 && extent <= 5 * sigma && shadow.radius * scale >= 1 && shadow.radius <= 2 * extent &&
				color(shadow.radius).a() <= 1)
			{
				BLGradientStop stops[9];
				for (int i = 0; i <= 8; ++i)
				{
					double depth = (8 - i) * std::min(shadow.radius, extent) / 8;
					stops[i] = {1 - depth / shadow.radius, i ? color(depth) : BLRgba32(shadow.color.argb & 0xffffff)};
				}
				return rounded_inset(ctx, r, shadow, scale, stops, stamps, crop);
			}
			double step = extent / bands;
			if (!step) return BL_SUCCESS;
			BL_PROPAGATE(ctx.set_stroke_width(step));
			for (int i = 0; i < bands; ++i)
			{
				auto depth = (i + .5) * step;
				auto radius = std::max(0., shadow.radius - depth);
				auto box = rect(r.expand(-depth));
				if (radius) BL_PROPAGATE(ctx.stroke_round_rect(BLRoundRect(box, radius, radius), color(depth)));
				else BL_PROPAGATE(ctx.stroke_rect(box, color(depth)));
			}
			return BL_SUCCESS;
		}

		BLResult primitive(BLContext& ctx, detail::StampTrial* stamps, DrawSite site, detail::StampKey key, Rect clip,
			Rect crop, double scale, auto render, bool symbol = false)
		{
			auto bounds = key.rect.expand(key.stroke / 2);
			if (bounds.intersect(clip).empty()) return BL_SUCCESS;
			if (!stamps || (!key.radius && !key.asset) || bounds.width * scale < 1 || bounds.height * scale < 1 ||
				bounds.width * scale > stamp_extent || bounds.height * scale > stamp_extent)
				return render(ctx, key.rect, key.color);

			auto original = key.rect;
			auto placed = place_stamp(key, crop, scale);
			if (!placed) return render(ctx, original, key.color);
			auto [x, y, width, height] = *placed;
			auto tint = key.color;
			// Share opaque coverage across tints. Translucent ink must premultiply
			// its color before edge coverage is applied, as in direct rendering.
			if (key.coverage()) key.color = {0xffffffff};
			auto stamp = stamps->sample(key, site, width, height, symbol, scale, render);
			if (!stamp) return render(ctx, original, tint);
			auto issue = [&]()
			{
				if (key.coverage()) return ctx.fill_mask(BLPointI{x, y}, *stamp, BLRgba32(tint.argb));
				return ctx.blit_image(BLPointI{x, y}, *stamp);
			};
			if (scale == 1) return issue();
			BL_PROPAGATE(ctx.save());
			BL_PROPAGATE(ctx.reset_transform());
			BL_PROPAGATE(issue());
			return ctx.restore();
		}

		BLResult paint_picture(BLContext& ctx, Picture const& picture, Point origin, Rect clip, Rect crop, double scale,
			detail::StampTrial* stamps)
		{
			auto dest = picture.rect.offset(origin);
			if (dest.intersect(clip).empty()) return BL_SUCCESS;
			auto bitmap = picture.image.bitmap();
			if (!bitmap)
			{
				BL_PROPAGATE(primitive(
					ctx, stamps, picture.site, {dest, {}, 0, 0, 0, 0, picture.image.identity()}, clip, crop, scale,
					[&picture](BLContext& target, Rect box, Color) { return picture.image.draw_symbol(target, box); },
					true));
				return BL_SUCCESS;
			}
			auto const& image = bitmap->native();
			bool nearest = picture.interpolation == Interpolation::none;
			if (nearest)
			{
				BL_PROPAGATE(ctx.save());
				BL_PROPAGATE(ctx.set_hint(BL_CONTEXT_HINT_PATTERN_QUALITY, BL_PATTERN_QUALITY_NEAREST));
			}
			if (picture.radius > 0)
			{
				auto paint = [&picture, &image](BLContext& target, Rect box, Color) -> BLResult
				{
					BLPattern pattern;
					BLMatrix2D fit(box.width / image.width(), 0, 0, box.height / image.height(), box.x, box.y);
					BL_PROPAGATE(pattern.create(image, BL_EXTEND_MODE_PAD, fit));
					BLCircle circle(box.x + box.width / 2, box.y + box.height / 2, picture.radius);
					// The padded pattern must not extend into the letterbox.
					BL_PROPAGATE(target.save());
					BL_PROPAGATE(target.clip_to_rect(rect(box)));
					BL_PROPAGATE(target.fill_circle(circle, pattern));
					return target.restore();
				};
				if (stamps && !nearest)
					BL_PROPAGATE(primitive(ctx, stamps, picture.site,
						{dest, {}, picture.radius, 0, 0, 0, bitmap->generation()}, clip, crop, scale, paint));
				else BL_PROPAGATE(paint(ctx, dest, {}));
			}
			else if (!nearest && picture.image.identity() &&
					 (dest.width * scale != image.width() || dest.height * scale != image.height()))
			{
				BL_PROPAGATE(primitive(ctx, stamps, picture.site, {dest, {}, 0, 0, 0, 0, picture.image.identity()},
					clip, crop, scale,
					[&image](BLContext& target, Rect box, Color) { return target.blit_image(rect(box), image); }));
			}
			else BL_PROPAGATE(ctx.blit_image(rect(dest), image));
			if (nearest) BL_PROPAGATE(ctx.restore());
			return BL_SUCCESS;
		}
		BLResult replay(BLContext& ctx, List const& list, Point origin, Rect clip, Rect crop,
			detail::TargetPlan const& program, detail::Samples samples, detail::StampTrial* stamps, BLRectI pixels,
			detail::CoverageTrial* coverage, detail::ReplayRanges* ranges)
		{
			auto start = detail::first_visible(list, origin, crop, program.view.scale,
				[&](double x, double y, double right, double bottom)
				{
					return x <= pixels.x && y <= pixels.y && right >= pixels.x + pixels.w &&
					       bottom >= pixels.y + pixels.h;
				});
			auto boxes = ranges ? ranges->ranges(list, start) : std::span<Rect const>{};
			while (start < list.ops().size())
			{
				auto span = detail::ReplayRanges::next(list.ops(), start, boxes, origin, clip);
				for (auto const& op : span)
				{
					if (auto shape = std::get_if<Shape>(&op))
					{
						BL_PROPAGATE(primitive(ctx, stamps, shape->site,
							{shape->rect.offset(origin), shape->color, shape->radius, shape->stroke, 0, 0}, clip, crop,
							program.view.scale, [shape](BLContext& target, Rect box, Color tint)
							{ return draw(target, *shape, box, tint); }));
						continue;
					}
					if (auto fade = std::get_if<VerticalFade>(&op))
					{
						auto r = fade->rect.offset(origin);
						if (r.intersect(clip).empty()) continue;
						BLGradient gradient;
						BL_PROPAGATE(gradient.create(BLLinearGradientValues(
							r.x, fade->from_bottom ? r.bottom() : r.y, r.x, fade->from_bottom ? r.y : r.bottom())));
						BL_PROPAGATE(gradient.add_stop(0, BLRgba32(fade->color.argb)));
						BL_PROPAGATE(gradient.add_stop(1, BLRgba32(fade->color.argb & 0x00ffffff)));
						BL_PROPAGATE(ctx.fill_rect(rect(r), gradient));
						continue;
					}
					if (auto shadow = std::get_if<InnerShadow>(&op))
					{
						if (shadow->blur > 0 && shadow->radius * 2 == shadow->rect.width &&
							shadow->rect.width == shadow->rect.height)
						{
							BL_PROPAGATE(primitive(ctx, stamps, shadow->site,
								{shadow->rect.offset(origin), shadow->color, shadow->radius, 0, shadow->blur,
									shadow->spread},
								clip, crop, program.view.scale,
								[shadow, scale = program.view.scale](BLContext& target, Rect box, Color)
								{
									auto ink = *shadow;
									ink.rect = box;
									return draw(target, ink, {}, box, scale);
								}));
						}
						else BL_PROPAGATE(draw(ctx, *shadow, origin, clip, program.view.scale, stamps, crop));
						continue;
					}
					if (auto text = std::get_if<Label>(&op))
					{
						if (coverage) BL_PROPAGATE(coverage->label(ctx, *text, origin, clip));
						else if (stamps) BL_PROPAGATE(stamps->label(ctx, *text, origin, clip, program.view.scale));
						else BL_PROPAGATE(detail::draw(ctx, *text, origin, clip, program.view.scale));
						continue;
					}
					if (auto picture = std::get_if<Picture>(&op))
					{
						BL_PROPAGATE(paint_picture(ctx, *picture, origin, clip, crop, program.view.scale, stamps));
						continue;
					}
					if (auto path = std::get_if<VectorPath>(&op))
					{
						auto pos = origin + path->origin;
						if (path->ink.offset(pos).intersect(clip).empty()) continue;
						auto color = BLRgba32(path->color.argb);
						if (path->stroke)
						{
							BL_PROPAGATE(ctx.save());
							BL_PROPAGATE(ctx.set_stroke_join(BL_STROKE_JOIN_ROUND));
							BL_PROPAGATE(ctx.set_stroke_width(path->stroke));
							BL_PROPAGATE(ctx.stroke_path(BLPoint(pos.x, pos.y), path->path.native(), color));
							BL_PROPAGATE(ctx.restore());
						}
						else BL_PROPAGATE(ctx.fill_path(BLPoint(pos.x, pos.y), path->path.native(), color));
						continue;
					}
					auto const& part = std::get<Placement>(op);
					auto const position = origin + part.origin;
					auto visible = clip;
					if (part.clip) visible = clip.intersect(part.clip->offset(origin));
					if (part.child()->bounds().offset(position).intersect(visible).empty()) continue;
					bool isolated = part.requires_isolation();
					// The same placement can be reached under different ancestor clips.
					// Demand culls this replay but must not change the compiled binding.
					auto child_crop = part.clip ? crop.intersect(part.clip->offset(origin)) : crop;
					auto found = !program.bindings.empty() && (isolated || detail::Policy::candidate(part)) ?
					                 program.binding(part, origin, child_crop) :
					                 nullptr;
					if (!found && isolated) return BL_ERROR_INVALID_STATE;
					auto read = found ? std::get_if<detail::Read>(&found->execution) : nullptr;
					if (part.clip || read) BL_PROPAGATE(ctx.save());
					// The device damage clip is already active. Only apply the authored
					// clip here; visible is the logical culling bound, not a new mask.
					if (part.clip) BL_PROPAGATE(ctx.clip_to_rect(rect(part.clip->offset(origin))));
					if (!found)
					{
						BL_PROPAGATE(replay(ctx, part.replay_target(), position, visible, child_crop, program, samples,
							stamps, pixels, coverage, ranges));
					}
					else if (read)
					{
						BL_PROPAGATE(ctx.reset_transform());
						BL_PROPAGATE(ctx.set_global_alpha(part.opacity));
						// BLPointI clips to an integer box, even if the inherited
						// viewport ends halfway through the outside pixel.
						BL_PROPAGATE(ctx.blit_image(BLPoint(read->offset), samples[read->index].pixels));
					}
					else
					{
						auto& circle = *std::get<Picture const*>(found->execution);
						BL_PROPAGATE(
							paint_picture(ctx, circle, position, visible, child_crop, program.view.scale, stamps));
					}
					if (part.clip || read) BL_PROPAGATE(ctx.restore());
				}
			}
			return BL_SUCCESS;
		}

		// Only follow the first painter path. A later opaque draw would require
		// reasoning about the intervening blends and isolated layer bindings.
		Rect initial_coverage(detail::TargetPlan const& program)
		{
			auto* list = program.scene.get();
			auto origin = program.view.origin;
			auto crop = program.view.bounds();
			while (!list->mask() && !list->ops().empty())
			{
				auto const& op = list->ops().front();
				if (auto shape = std::get_if<Shape>(&op))
				{
					if (shape->stroke || shape->radius || shape->color.argb >> 24 != 255) break;
					return crop.intersect(shape->rect.offset(origin));
				}
				auto part = std::get_if<Placement>(&op);
				if (!part || part->opacity != 1) break;
				if (part->clip) crop = crop.intersect(part->clip->offset(origin));
				if (!program.bindings.empty() && program.binding(*part, origin, crop)) break;
				origin = origin + part->origin;
				list = part->child().get();
			}
			return {};
		}

		Status issue(compute::Team& team, BLImage& image, detail::TargetPlan const& program, detail::Samples samples,
			Damage const& repairs, detail::StampTrial* stamps = nullptr, detail::CoverageTrial* coverage = nullptr)
		{
			if (!program.scene) return fail(Errc::invalid, "raster input");
			if (auto status = repairs.status(); !status) return status;
			if (repairs.empty()) return {};
			auto render = [&](unsigned& errors) -> BLResult
			{
				RasterHost host{team, stamps};
				BLRetinueExecutor executor{&host, RasterHost::dispatch};
				BLContextCreateInfo options{};
				options.thread_count = team.size();
				BLContext ctx;
				BL_PROPAGATE(bl_retinue_context_begin(&ctx, &image, &options, &executor));
				auto scale = program.view.scale;
				auto cover = initial_coverage(program);
				std::optional<detail::ReplayRanges> ranges;
				if (repairs.boxes().size() >= detail::ReplayRanges::minimum_repairs) ranges.emplace();
				for (auto box : repairs.boxes())
				{
					if (team.cancelled()) break;
					if (stamps) stamps->begin_repair();
					BLRectI pixels(box.x1, box.y1, box.x2 - box.x1, box.y2 - box.y1);
					BL_PROPAGATE(ctx.save());
					if (cover.x * scale > box.x1 || cover.y * scale > box.y1 || cover.right() * scale < box.x2 ||
						cover.bottom() * scale < box.y2)
					{
						BL_PROPAGATE(ctx.clear_rect(pixels));
					}
					BL_PROPAGATE(ctx.clip_to_rect(pixels));
					BL_PROPAGATE(ctx.scale(scale));
					Rect clip{pixels.x / scale, pixels.y / scale, pixels.w / scale, pixels.h / scale};
					BL_PROPAGATE(replay(ctx, *program.scene, program.view.origin, clip, program.view.bounds(), program,
						samples, stamps, pixels, coverage, ranges ? &*ranges : nullptr));
					BL_PROPAGATE(ctx.restore());
				}
				if (program.scene->mask())
				{
					BL_PROPAGATE(ctx.set_comp_op(BL_COMP_OP_DST_IN));
					BL_PROPAGATE(ctx.blit_image(BLPointI{0, 0}, samples[samples.size() - 1].pixels));
				}
				BL_PROPAGATE(ctx.flush(BL_CONTEXT_FLUSH_SYNC));
				errors = unsigned(ctx.accumulated_error_flags());
				return ctx.end();
			};
			unsigned errors = 0;
			if (auto result = render(errors); result != BL_SUCCESS)
				return fail(Errc::raster, "Blend2D issue", unsigned(result));
			if (errors) return fail(Errc::raster, "Blend2D flush", errors);
			if (stamps && stamps->failed()) return fail(Errc::raster, "prepare frame stamp");
			if (team.cancelled()) return fail(Errc::cancelled, "raster");
			return {};
		}

		// Blend2D has completed this target. Copy only proven opaque final
		// rectangles. Never retain an alias to a host's rotating backing.
		void capture(detail::ProductIndex& output, detail::Capture const& item, Buffer const& buffer, std::size_t limit)
		{
			auto [width, height] = item.sampling.size;
			if (output.pixels + std::size_t(width) * height > limit ||
				output.entries.size() == detail::ProductIndex::capacity)
				return;
			auto [x, y] = item.offset;
			auto ptr = buffer.pixels().data() + std::size_t(y) * buffer.stride() + x;
			BLImage region, copy;
			if (region.create_from_data_const(
					width, height, BL_FORMAT_PRGB32, ptr, std::intptr_t(buffer.stride()) * 4) != BL_SUCCESS ||
				copy.assign_deep(region) != BL_SUCCESS)
				return;
			output.remember({item.source.get(), item.sampling}, {item.source, std::move(copy), 0}, limit);
		}
	} // namespace

	Result<detail::Sample> detail::isolate(compute::Team& team, TargetPlan const& program, Samples samples)
	{
		auto size = program.view.size;
		BLImage pixels;
		auto result = pixels.create(size.width, size.height, BL_FORMAT_PRGB32);
		if (result != BL_SUCCESS) return fail(Errc::raster, "layer allocation", unsigned(result));
		auto status = issue(team, pixels, program, samples, Damage(size));
		if (!status) return std::unexpected(status.error());
		return Sample{program.scene, program.view, std::move(pixels)};
	}

	std::size_t Output::layer_bytes() const
	{
		auto bytes = samples_ ? samples_->pixels() * sizeof(std::uint32_t) : 0;
		return bytes + (preparation_ ? preparation_->ready()->bytes : 0);
	}

	detail::Prepared Output::snapshot()
	{
		return preparation_ ? preparation_->ready() : nullptr;
	}

	void Output::retire()
	{
		if (preparation_) preparation_->previous->next.withdraw();
		preparation_.reset();
	}

	void Output::prepare_optional(compute::Executor& pool)
	{
		if (!preparation_ || pool.size() < 2 || std::exchange(preparation_->offered, true)) return;
		auto& slot = preparation_->previous->next;
		if (!slot.admit(preparation_->requests.empty() ? 0 : preparation_->requested)) return;
		compute::Graph work;
		auto job = work.produce(
			[pending = preparation_](compute::Team& team)
			{
				pending->build(team);
				return true;
			});
		if (!std::move(work).submit(pool, job, [](Result<bool>) noexcept {}))
			slot.abandon(detail::Coverage::Successor::failed);
	}

	compute::Product<Candidate> Pass::encode(compute::Graph& graph, Scene scene) &&
	{
		// Layout can overlap an already admitted job. Request its lane
		// back when the new frame actually reaches raster demand.
		if (ready_) ready_->next.withdraw();
		detail::Compiler compiler(graph, history_ ? history_->layers.get() : nullptr, buffer_.size_);
		auto [program, sources] = compiler.compile(std::move(scene), {{}, buffer_.size_, scale_}, &repairs_);
		return graph.gather<detail::Sample>(sources,
			[pass = std::move(*this), program = std::move(program), observed = std::move(compiler.observations),
				materialized = compiler.materialized, captures = std::move(compiler.captures),
				limit = compiler.limit()](compute::Team& team, detail::Samples samples) mutable -> Result<Candidate>
			{
				auto& buffer = pass.buffer_;
				if (!buffer.data_) return fail(Errc::invalid, "raster backing");
				BLImage image;
				auto [width, height] = buffer.size_;
				auto result = image.create_from_data_mut(
					width, height, BL_FORMAT_PRGB32, buffer.data_.get(), std::intptr_t(buffer.stride_) * 4);
				if (result != BL_SUCCESS) return fail(Errc::raster, "raster backing", unsigned(result));
				std::size_t required = 0;
				for (std::size_t i = 0; i < samples.size(); ++i)
				{
					auto size = samples[i].sampling.size;
					required += std::size_t(size.width) * size.height;
				}
				auto prior = pass.history_ ? pass.history_->stamps : nullptr;
				auto previous = pass.history_ ? &pass.history_->demand : nullptr;
				detail::StampTrial trial(prior, previous, limit, required, team.size() > 1);
				std::optional<detail::CoverageTrial> coverage;
				if (pass.stable_) coverage.emplace(program.scene, std::move(pass.ready_), pass.scale_, limit);
				auto status =
					issue(team, image, program, samples, pass.repairs_, &trial, coverage ? &*coverage : nullptr);
				if (!status) return std::unexpected(status.error());
				detail::History next;
				auto demand = trial.feedback();
				auto stamps = std::move(trial).finish();
				auto old = pass.history_ ? pass.history_->layers.get() : nullptr;
				bool retain = old && detail::Policy::descend(*program.scene);
				std::shared_ptr<detail::ProductIndex const> layers;
				// A new stamp or a changed prediction is not a change to the
				// layer index. Rebuild only for writers, expiry or pressure.
				if (retain && !materialized && captures.empty() && !observed &&
					old->pixels + (stamps ? stamps->pixels : 0) <= limit && old->live())
					layers = pass.history_->layers;
				else if (samples.size() || observed || !captures.empty() || retain)
				{
					auto updated = std::make_shared<detail::ProductIndex>();
					if (old) updated->entries.reserve(old->entries.size());
					for (std::size_t i = 0; i < samples.size(); ++i)
					{
						auto& sample = samples[i];
						if (auto owner = sample.source.lock())
							updated->remember({owner.get(), sample.sampling}, {owner, sample.pixels, 0}, limit);
					}
					for (auto const& item : captures)
					{
						if (team.cancelled()) return fail(Errc::cancelled, "capture");
						capture(*updated, item, buffer, limit);
					}
					// Required reads and earned captures have first claim.
					if (stamps && updated->pixels + stamps->pixels > limit) stamps.reset();
					auto room = limit - (stamps ? stamps->pixels : 0);
					if (observed) updated->inherit(*observed, room);
					if (retain) updated->inherit(*old, room);
					if (!updated->entries.empty()) layers = std::move(updated);
				}
				if (layers || stamps || !demand.empty())
				{
					if (layers.get() == old && stamps == prior && previous && demand.unchanged(*previous))
						next = std::move(pass.history_);
					else
						next = std::make_shared<detail::Residency>(
							std::move(layers), std::move(stamps), std::move(demand));
				}
				auto free_bytes = (limit - (next ? next->pixels() : 0)) * sizeof(std::uint32_t);
				return Candidate{std::move(buffer), std::move(pass.ticket_), std::move(pass.changes_), std::move(next),
					coverage ? std::move(*coverage).finish(free_bytes) : nullptr};
			});
	}

} // namespace retinue::paint
