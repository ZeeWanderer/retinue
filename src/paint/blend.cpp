module;

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <utility>
#include <variant>
#include <blend2d/retinue_executor.h>

module retinue.raster;
import :layers_p;
import :stamps_p;
import retinue.compute;

namespace retinue::paint
{
	namespace
	{

		void dispatch(void* owner, std::uint32_t count, BLRetinueLane body, void* batch) noexcept
		{
			static_cast<compute::Team*>(owner)->lanes(count, [=](unsigned i) noexcept { body(batch, i); });
		}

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

		// Inside a rounded rectangle the distance to a straight edge is linear,
		// and the distance to a corner is radial. The centre must be clear.
		BLResult rounded_inset(BLContext& ctx, Rect r, double radius, double scale, BLGradientStop const (&stops)[9])
		{
			double left = r.x + radius, right = r.right() - radius;
			double top = r.y + radius, bottom = r.bottom() - radius;
			// Snap only the internal partition. Two fractional clips touching the
			// same pixel would apply source-over twice and leave a visible seam.
			auto split = [scale](double v)
			{
				return std::round(v * scale) / scale;
			};
			auto x0 = split(left), x1 = split(right), y0 = split(top), y1 = split(bottom);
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

		BLResult draw(BLContext& ctx, InnerShadow const& shadow, Point origin, Rect clip, double scale)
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
				return rounded_inset(ctx, r, shadow.radius, scale, stops);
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

		BLResult draw(BLContext& ctx, Label const& label, Point origin, Rect clip)
		{
			auto pos = origin + label.origin;
			if (label.content->ink.offset(pos).intersect(clip).empty()) return BL_SUCCESS;
			for (auto& line : label.content->runs)
			{
				if (line.glyphs.empty()) continue;
				// BLGlyphRun is a strided, read-only input, but its C data members are void*.
				auto* glyphs = const_cast<Glyph*>(line.glyphs.data());
				BLGlyphRun run{};
				run.glyph_data = &glyphs->id;
				run.placement_data = &glyphs->position;
				run.size = line.glyphs.size();
				run.glyph_advance = run.placement_advance = sizeof(Glyph);
				run.placement_type = BL_GLYPH_PLACEMENT_TYPE_USER_UNITS;
				BL_PROPAGATE(ctx.fill_glyph_run(BLPoint(pos.x, pos.y), line.font, run, BLRgba32(label.color.argb)));
			}
			return BL_SUCCESS;
		}

		BLResult primitive(BLContext& ctx, detail::StampTrial* stamps, detail::StampKey key, Rect clip, Rect crop,
			double scale, auto render, bool symbol = false)
		{
			auto bounds = key.rect.expand(key.stroke / 2);
			if (bounds.intersect(clip).empty()) return BL_SUCCESS;
			if (!stamps || (!key.radius && !key.asset) || bounds.width * scale < 1 || bounds.height * scale < 1 ||
				bounds.width * scale > 72 || bounds.height * scale > 72)
				return render(ctx, key.rect, key.color);

			// Integer device translation is the only placement detail a stamp can
			// discard. In particular don't key on logical coordinates rounded to points.
			auto x = int(std::floor(bounds.x * scale)), y = int(std::floor(bounds.y * scale));
			auto width = int(std::ceil(bounds.right() * scale)) - x;
			auto height = int(std::ceil(bounds.bottom() * scale)) - y;
			// A fractional crop would mask the edge twice on replay.
			if (crop.x * scale > x || crop.y * scale > y || crop.right() * scale < x + width ||
				crop.bottom() * scale < y + height)
				return render(ctx, key.rect, key.color);
			auto original = key.rect;
			auto tint = key.color;
			// Share opaque coverage across tints. Translucent ink must premultiply
			// its color before edge coverage is applied, as in direct rendering.
			if (key.coverage()) key.color = {0xffffffff};
			key.rect.x -= x / scale;
			key.rect.y -= y / scale;
			auto local = key.rect;
			// Equivalent translations can differ by a few ULPs after subtraction.
			// Keep 24 fractional device bits in the key, not in the geometry.
			auto precision = scale * 0x1p24;
			key.rect.x = std::nearbyint(local.x * precision);
			key.rect.y = std::nearbyint(local.y * precision);
			if (key.asset)
			{
				key.rect.width *= scale;
				key.rect.height *= scale;
			}
			auto stamp = stamps->sample(key, width, height, symbol,
				[&](BLImage& image)
				{
					BLContext target;
					return target.begin(image) == BL_SUCCESS && target.clear_all() == BL_SUCCESS &&
					       target.scale(scale) == BL_SUCCESS && render(target, local, key.color) == BL_SUCCESS &&
					       target.end() == BL_SUCCESS;
				});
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

		BLResult replay(BLContext& ctx, List const& list, Point origin, Rect clip, Rect crop,
			detail::Program const& program, detail::Samples samples, detail::StampTrial* stamps)
		{
			for (auto const& op : list.ops())
			{
				if (auto shape = std::get_if<Shape>(&op))
				{
					BL_PROPAGATE(primitive(ctx, stamps,
						{shape->rect.offset(origin), shape->color, shape->radius, shape->stroke, 0, 0}, clip, crop,
						program.view.scale,
						[&](BLContext& target, Rect box, Color tint) { return draw(target, *shape, box, tint); }));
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
						BL_PROPAGATE(primitive(ctx, stamps,
							{shadow->rect.offset(origin), shadow->color, shadow->radius, 0, shadow->blur,
								shadow->spread},
							clip, crop, program.view.scale,
							[&](BLContext& target, Rect box, Color)
							{
								auto ink = *shadow;
								ink.rect = box;
								return draw(target, ink, {}, box, program.view.scale);
							}));
					}
					else BL_PROPAGATE(draw(ctx, *shadow, origin, clip, program.view.scale));
					continue;
				}
				if (auto text = std::get_if<Label>(&op))
				{
					BL_PROPAGATE(draw(ctx, *text, origin, clip));
					continue;
				}
				if (auto picture = std::get_if<Picture>(&op))
				{
					auto dest = picture->rect.offset(origin);
					if (dest.intersect(clip).empty()) continue;
					auto bitmap = picture->image.bitmap();
					if (!bitmap)
					{
						BL_PROPAGATE(primitive(
							ctx, stamps, {dest, {}, 0, 0, 0, 0, picture->image.identity()}, clip, crop,
							program.view.scale, [&](BLContext& target, Rect box, Color)
							{ return picture->image.draw_symbol(target, box); }, true));
						continue;
					}
					auto const& image = bitmap->native();
					bool nearest = picture->interpolation == Interpolation::none;
					if (nearest)
					{
						BL_PROPAGATE(ctx.save());
						BL_PROPAGATE(ctx.set_hint(BL_CONTEXT_HINT_PATTERN_QUALITY, BL_PATTERN_QUALITY_NEAREST));
					}
					if (picture->radius > 0)
					{
						BLPattern pattern;
						BLMatrix2D fit(dest.width / image.width(), 0, 0, dest.height / image.height(), dest.x, dest.y);
						BL_PROPAGATE(pattern.create(image, BL_EXTEND_MODE_PAD, fit));
						BLCircle circle(dest.x + dest.width / 2, dest.y + dest.height / 2, picture->radius);
						// Keep the slot mask independent of the fitted artwork.
						// A padded pattern must not stretch its edge pixels into the letterbox.
						BL_PROPAGATE(ctx.save());
						BL_PROPAGATE(ctx.clip_to_rect(rect(dest)));
						BL_PROPAGATE(ctx.fill_circle(circle, pattern));
						BL_PROPAGATE(ctx.restore());
					}
					else if (!nearest && picture->image.identity() &&
							 (dest.width * program.view.scale != image.width() ||
								 dest.height * program.view.scale != image.height()))
					{
						BL_PROPAGATE(primitive(ctx, stamps, {dest, {}, 0, 0, 0, 0, picture->image.identity()}, clip,
							crop, program.view.scale,
							[&](BLContext& target, Rect box, Color) { return target.blit_image(rect(box), image); }));
					}
					else BL_PROPAGATE(ctx.blit_image(rect(dest), image));
					if (nearest) BL_PROPAGATE(ctx.restore());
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
				if (part.child->bounds().offset(position).intersect(visible).empty()) continue;
				bool isolated = part.opacity != 1 || part.child->mask();
				// The same placement can be reached under different ancestor clips.
				// Demand culls this replay but must not change the compiled binding.
				auto child_crop = part.clip ? crop.intersect(part.clip->offset(origin)) : crop;
				auto found = !program.bindings.empty() && (isolated || detail::LayerPolicy::candidate(*part.child)) ?
				                 program.binding(part, origin, child_crop) :
				                 nullptr;
				if (!found && isolated) return BL_ERROR_INVALID_STATE;
				if (part.clip || found) BL_PROPAGATE(ctx.save());
				// The device damage clip is already active. Only apply the authored
				// clip here; visible is the logical culling bound, not a new mask.
				if (part.clip) BL_PROPAGATE(ctx.clip_to_rect(rect(part.clip->offset(origin))));
				if (!found)
				{
					BL_PROPAGATE(replay(ctx, *part.child, position, visible, child_crop, program, samples, stamps));
				}
				else
				{
					BL_PROPAGATE(ctx.reset_transform());
					BL_PROPAGATE(ctx.set_global_alpha(part.opacity));
					BL_PROPAGATE(ctx.blit_image(found->offset, samples[found->index].pixels));
				}
				if (part.clip || found) BL_PROPAGATE(ctx.restore());
			}
			return BL_SUCCESS;
		}

		// Only follow the first painter path. A later opaque draw would require
		// reasoning about the intervening blends and isolated layer bindings.
		Rect initial_coverage(detail::Program const& program)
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
				list = part->child.get();
			}
			return {};
		}

		Status issue(compute::Team& team, BLImage& image, detail::Program const& program, detail::Samples samples,
			Damage const& repairs, detail::StampTrial* stamps = nullptr)
		{
			if (!program.scene) return fail(Errc::invalid, "raster input");
			if (auto status = repairs.status(); !status) return status;
			if (repairs.empty()) return {};
			auto render = [&](unsigned& errors) -> BLResult
			{
				BLRetinueExecutor executor{&team, dispatch};
				BLContextCreateInfo options{};
				options.thread_count = team.size();
				BLContext ctx;
				BL_PROPAGATE(bl_retinue_context_begin(&ctx, &image, &options, &executor));
				auto scale = program.view.scale;
				auto cover = initial_coverage(program);
				for (auto box : repairs.boxes())
				{
					if (team.cancelled()) break;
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
						samples, stamps));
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
			if (team.cancelled()) return fail(Errc::cancelled, "raster");
			return {};
		}

		// Blend2D has completed this target. Copy only proven opaque final
		// rectangles. Never retain an alias to a host's rotating backing.
		void capture(detail::Residency& output, detail::Capture const& item, Buffer const& buffer, std::size_t limit)
		{
			auto [width, height] = item.sampling.size;
			if (output.pixels + std::size_t(width) * height > limit ||
				output.entries.size() == detail::Residency::capacity)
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

	Result<detail::Sample> detail::isolate(compute::Team& team, Program const& program, Samples samples)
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
		return samples_ ? samples_->pixels * sizeof(std::uint32_t) : 0;
	}

	compute::Product<Candidate> Pass::encode(compute::Graph& graph, Scene scene) &&
	{
		detail::Compiler compiler(graph, history_.get(), buffer_.size_);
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
				detail::StampTrial trial(prior, limit, required);
				auto status = issue(team, image, program, samples, pass.repairs_, &trial);
				if (!status) return std::unexpected(status.error());
				detail::History next;
				auto stamps = std::move(trial).finish();
				auto retain = pass.history_ && detail::LayerPolicy::descend(*program.scene);
				if (samples.size() || observed || retain || stamps)
				{
					// An import-only frame changes neither the evidence nor the product set.
					// Keep the accepted index immutable even with multiple passes in flight.
					if (!materialized && captures.empty() && !observed && pass.history_ && stamps == prior &&
						(retain || pass.history_->entries.empty()) && pass.history_->pixels <= limit &&
						pass.history_->live())
						next = std::move(pass.history_);
					else
					{
						auto updated = std::make_shared<detail::Residency>();
						if (pass.history_) updated->entries.reserve(pass.history_->entries.size());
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
						// Don't let a stamp inside an earned full-target layer
						// permanently prevent that layer from fitting.
						if (stamps && updated->pixels + stamps->pixels <= limit)
						{
							updated->pixels += stamps->pixels;
							updated->stamps = std::move(stamps);
						}
						if (observed) updated->inherit(*observed, limit);
						// Partial repairs leave other mounted products untouched.
						if (retain) updated->inherit(*pass.history_, limit);
						next = std::move(updated);
					}
				}
				return Candidate{std::move(buffer), std::move(pass.ticket_), std::move(pass.changes_), std::move(next)};
			});
	}

} // namespace retinue::paint
