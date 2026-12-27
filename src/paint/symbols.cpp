module;
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <expected>
#include <memory>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <blend2d/blend2d.h>
#include <nanosvg.h>

module retinue.media;

namespace retinue::paint
{
	struct Asset::Symbol
	{
		struct Layer
		{
			BLPath path;
			BLRgba32 fill{}, stroke{};
			float width{}, miter{};
			BLStrokeJoin join{};
			BLStrokeCap cap{};
			BLFillRule rule{};
		};
		double width{}, height{};
		std::vector<Layer> layers;
	};

	namespace
	{
		// An address can be recycled while its last rendition is still resident.
		std::atomic<std::uint64_t> next_id{1};

		BLRgba32 color(NSVGpaint const& source, float opacity)
		{
			if (source.type != NSVG_PAINT_COLOR) return BLRgba32(0);
			auto c = source.color;
			return BLRgba32(c & 255, c >> 8 & 255, c >> 16 & 255, std::lround((c >> 24) * opacity));
		}
	} // namespace

	Result<Asset> Asset::open(char const* path)
	{
		if (!std::string_view(path).ends_with(".svg"))
		{
			auto bitmap = Image::open(path);
			if (!bitmap) return std::unexpected(bitmap.error());
			Asset result(std::move(*bitmap));
			result.id_ = next_id.fetch_add(1, std::memory_order_relaxed);
			return result;
		}

		// Only packaged, flat-color artwork comes through here. Parse once, then
		// release the XML and parser objects before publishing immutable paths.
		std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> svg(nsvgParseFromFile(path, "px", 96), nsvgDelete);
		if (!svg || !(svg->width > 0 && svg->height > 0) || !std::isfinite(svg->width + svg->height))
			return fail(Errc::decode, "symbol viewport");
		auto symbol = std::make_shared<Symbol>();
		symbol->width = svg->width;
		symbol->height = svg->height;
		for (auto shape = svg->shapes; shape; shape = shape->next)
		{
			if (!(shape->flags & NSVG_FLAGS_VISIBLE)) continue;
			auto solid = [](NSVGpaint paint)
			{
				return paint.type == NSVG_PAINT_COLOR || paint.type == NSVG_PAINT_NONE;
			};
			if (!solid(shape->fill) || !solid(shape->stroke) || shape->strokeDashCount)
				return fail(Errc::decode, "unsupported symbol paint");
			auto& layer = symbol->layers.emplace_back();
			layer.fill = color(shape->fill, shape->opacity);
			layer.stroke = color(shape->stroke, shape->opacity);
			layer.width = shape->strokeWidth;
			layer.miter = shape->miterLimit;
			layer.rule = shape->fillRule == NSVG_FILLRULE_EVENODD ? BL_FILL_RULE_EVEN_ODD : BL_FILL_RULE_NON_ZERO;
			layer.join = shape->strokeLineJoin == NSVG_JOIN_ROUND ? BL_STROKE_JOIN_ROUND :
			             shape->strokeLineJoin == NSVG_JOIN_BEVEL ? BL_STROKE_JOIN_BEVEL :
			                                                        BL_STROKE_JOIN_MITER_BEVEL;
			layer.cap = shape->strokeLineCap == NSVG_CAP_ROUND  ? BL_STROKE_CAP_ROUND :
			            shape->strokeLineCap == NSVG_CAP_SQUARE ? BL_STROKE_CAP_SQUARE :
			                                                      BL_STROKE_CAP_BUTT;
			for (auto contour = shape->paths; contour; contour = contour->next)
			{
				auto p = contour->pts;
				if (contour->npts < 4 || (contour->npts - 1) % 3 || layer.path.move_to(p[0], p[1]))
					return fail(Errc::decode, "symbol contour");
				for (int i = 1; i < contour->npts; i += 3)
				{
					auto q = p + 2 * i;
					if (layer.path.cubic_to(q[0], q[1], q[2], q[3], q[4], q[5]))
						return fail(Errc::decode, "symbol curve");
				}
				if (contour->closed && layer.path.close()) return fail(Errc::decode, "symbol closure");
			}
		}
		if (symbol->layers.empty()) return fail(Errc::decode, "empty symbol");
		Asset result(std::move(symbol));
		result.id_ = next_id.fetch_add(1, std::memory_order_relaxed);
		return result;
	}

	double Asset::width() const
	{
		if (auto image = bitmap()) return image->width();
		return std::get<Geometry>(source_)->width;
	}

	double Asset::height() const
	{
		if (auto image = bitmap()) return image->height();
		return std::get<Geometry>(source_)->height;
	}

	BLResult Asset::draw_symbol(BLContext& context, Rect box) const
	{
		if (bitmap()) return BL_ERROR_INVALID_STATE;
		auto& symbol = *std::get<Geometry>(source_);
		BL_PROPAGATE(context.save());
		BL_PROPAGATE(context.clip_to_rect(BLRect(box.x, box.y, box.width, box.height)));
		BL_PROPAGATE(context.translate(box.x, box.y));
		BL_PROPAGATE(context.scale(box.width / symbol.width, box.height / symbol.height));
		for (auto& layer : symbol.layers)
		{
			if (layer.fill.value >> 24)
			{
				BL_PROPAGATE(context.set_fill_rule(layer.rule));
				BL_PROPAGATE(context.fill_path(layer.path, layer.fill));
			}
			if ((layer.stroke.value >> 24) && layer.width > 0)
			{
				BL_PROPAGATE(context.set_stroke_caps(layer.cap));
				BL_PROPAGATE(context.set_stroke_join(layer.join));
				BL_PROPAGATE(context.set_stroke_miter_limit(layer.miter));
				BL_PROPAGATE(context.set_stroke_width(layer.width));
				BL_PROPAGATE(context.stroke_path(layer.path, layer.stroke));
			}
		}
		return context.restore();
	}

	Result<Image> Asset::rasterize(int edge) const
	{
		if (edge < 1) return fail(Errc::invalid, "asset size");
		auto scale = double(edge) / std::max(width(), height());
		auto w = std::max(1, int(std::round(width() * scale)));
		auto h = std::max(1, int(std::round(height() * scale)));
		if (auto image = bitmap()) return image->resample(w, h);
		BLImage target;
		BLContext context;
		if (target.create(w, h, BL_FORMAT_PRGB32) || context.begin(target) || context.clear_all() ||
			draw_symbol(context, {0, 0, double(w), double(h)}) || context.end())
			return fail(Errc::raster, "rasterize symbol");
		return Image(std::move(target));
	}
} // namespace retinue::paint
