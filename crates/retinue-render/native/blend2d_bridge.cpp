#include <blend2d.h>
#include <blend2d/retinue_executor.h>
#include <new>
#include <stdint.h>
#include <string.h>

typedef struct RetinueBlendPainter {
  BLImage image;
  BLContext context;
} RetinueBlendPainter;

typedef struct RetinueGlyph {
  uint32_t id;
  double x;
  double y;
} RetinueGlyph;

extern "C" {

BLFont* retinue_bl_font_create(
    const uint8_t* bytes, size_t len, uint32_t index, float size,
    BLDestroyExternalDataFunc destroy, void* user_data, BLResult* result_out) {
  BLFontData data;
  *result_out = data.create_from_data(BLSpan<const uint8_t>{bytes, len}, destroy, user_data);
  if (*result_out != BL_SUCCESS) {
    destroy(nullptr, const_cast<uint8_t*>(bytes), user_data);
    return nullptr;
  }
  BLFontFace face;
  *result_out = face.create_from_data(data, index);
  if (*result_out != BL_SUCCESS) return nullptr;
  auto* font = new (std::nothrow) BLFont;
  if (!font) {
    *result_out = BL_ERROR_OUT_OF_MEMORY;
    return nullptr;
  }
  *result_out = font->create_from_face(face, size);
  if (*result_out != BL_SUCCESS) {
    delete font;
    return nullptr;
  }
  return font;
}

void retinue_bl_font_destroy(BLFont* font) {
  delete font;
}

static BLGlyphRun positioned_run(const RetinueGlyph* glyphs, size_t count) {
  BLGlyphRun run{};
  if (!count) return run;
  run.glyph_data = (void*)&glyphs[0].id;
  run.placement_data = (void*)&glyphs[0].x;
  run.size = count;
  run.glyph_advance = sizeof(RetinueGlyph);
  run.placement_advance = sizeof(RetinueGlyph);
  run.placement_type = BL_GLYPH_PLACEMENT_TYPE_USER_UNITS;
  return run;
}

BLPath* retinue_bl_outline_create(const BLFontCore* font, const RetinueGlyph* glyphs,
                                  size_t count, size_t* bytes, BLResult* result) {
  auto* path = new (std::nothrow) BLPath;
  if (!path) {
    *result = BL_ERROR_OUT_OF_MEMORY;
    return nullptr;
  }
  BLGlyphRun run = positioned_run(glyphs, count);
  *result = bl_font_get_glyph_run_outlines(font, &run, nullptr, path, nullptr, nullptr);
  if (*result != BL_SUCCESS) {
    delete path;
    return nullptr;
  }
  *bytes = sizeof(*path) + path->byte_capacity();
  return path;
}

void retinue_bl_outline_destroy(BLPath* path) { delete path; }

BLResult retinue_bl_fill_outline(RetinueBlendPainter* painter, const BLPath* path,
                                 double x, double y, double scale, uint32_t color) {
  const BLPoint factor = {scale, scale}, origin = {x / scale, y / scale};
  BLResult result = bl_context_save(&painter->context, nullptr);
  if (result != BL_SUCCESS) return result;
  result = bl_context_apply_transform_op(&painter->context, BL_TRANSFORM_OP_SCALE, &factor);
  if (result == BL_SUCCESS)
    result = bl_context_fill_path_d_rgba32(&painter->context, &origin, path, color);
  BLResult restored = bl_context_restore(&painter->context, nullptr);
  return result == BL_SUCCESS ? restored : result;
}

BLResult retinue_bl_fill_glyph_run(
    RetinueBlendPainter* painter, const BLFontCore* font,
    const RetinueGlyph* glyphs, size_t count, double x, double y,
    double scale, uint32_t color) {
  if (!count) return BL_SUCCESS;
  BLGlyphRun run = positioned_run(glyphs, count);
  BLPoint factor = {scale, scale};
  BLPoint origin = {x / scale, y / scale};
  BLResult result = bl_context_save(&painter->context, NULL);
  if (result != BL_SUCCESS) return result;
  result = bl_context_apply_transform_op(&painter->context, BL_TRANSFORM_OP_SCALE, &factor);
  if (result == BL_SUCCESS) {
    result = bl_context_fill_glyph_run_d_rgba32(&painter->context, &origin, font, &run, color);
  }
  BLResult restored = bl_context_restore(&painter->context, NULL);
  return result == BL_SUCCESS ? restored : result;
}

BLResult retinue_bl_runtime_resources(size_t* values) {
  BLRuntimeResourceInfo info{};
  BLResult result = bl_runtime_query_info(BL_RUNTIME_INFO_TYPE_RESOURCE, &info);
  values[0] = info.vm_used;
  values[1] = info.vm_reserved;
  values[2] = info.zm_used;
  values[3] = info.zm_reserved;
  values[4] = info.dynamic_pipeline_count;
  return result;
}

// The caller owns zeroed coverage storage. Never start a second worker pool
// while constructing a substitute on an admitted lane.
BLResult retinue_bl_sample_glyph_run(uint8_t* pixels, int width, int height,
    const BLFontCore* font, const RetinueGlyph* glyphs, size_t count,
    double x, double y, double scale) {
  RetinueBlendPainter p;
  BLResult r = p.image.create_from_data_mut(width, height, BL_FORMAT_A8, pixels, width);
  if (r != BL_SUCCESS) return r;
  r = p.context.begin(p.image);
  if (r != BL_SUCCESS) return r;
  r = retinue_bl_fill_glyph_run(&p, font, glyphs, count, x, y, scale, 0xffffffffu);
  BLResult end = p.context.end();
  return r == BL_SUCCESS ? end : r;
}

static RetinueBlendPainter* create_painter(
    uint8_t* pixels,
    int width,
    int height,
    intptr_t stride,
    uint32_t thread_count,
    const BLRetinueExecutor* executor,
    BLResult* result_out) {
  if (!pixels || width <= 0 || height <= 0 || stride < (intptr_t)width * 4 || !thread_count) {
    if (result_out) *result_out = BL_ERROR_INVALID_VALUE;
    return nullptr;
  }
  auto* painter = new (std::nothrow) RetinueBlendPainter;
  if (!painter) {
    if (result_out) *result_out = BL_ERROR_OUT_OF_MEMORY;
    return nullptr;
  }

  BLResult result = painter->image.create_from_data_mut(width, height, BL_FORMAT_PRGB32, pixels, stride);
  if (result == BL_SUCCESS) {
    BLContextCreateInfo options{};
    options.thread_count = thread_count;
    if (executor)
      result = bl_retinue_context_begin(&painter->context, &painter->image, &options, executor);
    else
      result = painter->context.begin(painter->image, options);
  }
  if (result == BL_SUCCESS) {
    result = painter->context.set_hint(BL_CONTEXT_HINT_PATTERN_QUALITY, BL_PATTERN_QUALITY_BILINEAR);
  }
  if (result != BL_SUCCESS) {
    delete painter;
    painter = nullptr;
  }
  if (result_out) {
    *result_out = result;
  }
  return painter;
}

RetinueBlendPainter* retinue_bl_painter_create(
    uint8_t* pixels, int width, int height, intptr_t stride, uint32_t threads, BLResult* result) {
  return create_painter(pixels, width, height, stride, threads, nullptr, result);
}

RetinueBlendPainter* retinue_bl_painter_create_hosted(
    uint8_t* pixels, int width, int height, intptr_t stride, uint32_t threads,
    decltype(BLRetinueExecutor::run) run, BLResult* result) {
  const BLRetinueExecutor executor{nullptr, run};
  return create_painter(pixels, width, height, stride, threads, &executor, result);
}

BLResult retinue_bl_painter_destroy(RetinueBlendPainter* painter, uint32_t* errors_out) {
  *errors_out = 0;
  if (!painter) {
    return BL_SUCCESS;
  }
  BLResult result = bl_context_flush(&painter->context, BL_CONTEXT_FLUSH_SYNC);
  BLResult property_result = bl_object_get_property_uint32(
      &painter->context, "accumulated_error_flags", sizeof("accumulated_error_flags") - 1, errors_out);
  BLResult end_result = bl_context_end(&painter->context);
  delete painter;
  return result != BL_SUCCESS ? result :
      property_result != BL_SUCCESS ? property_result : end_result;
}

uint32_t retinue_bl_painter_thread_count(const RetinueBlendPainter* painter) {
  return painter->context.thread_count();
}

BLImage* retinue_bl_image_create(
    uint8_t* pixels, int width, int height, intptr_t stride, int mask,
    BLDestroyExternalDataFunc destroy, void* user_data, BLResult* result_out) {
  auto* image = new (std::nothrow) BLImage;
  if (!image) {
    *result_out = BL_ERROR_OUT_OF_MEMORY;
    return NULL;
  }
  *result_out = image->create_from_data_const(width, height, mask ? BL_FORMAT_A8 : BL_FORMAT_PRGB32,
      pixels, stride, destroy, user_data);
  if (*result_out != BL_SUCCESS) {
    delete image;
    return NULL;
  }
  return image;
}

void retinue_bl_image_destroy(BLImage* image) {
  delete image;
}

BLResult retinue_bl_image_resample(const BLImageCore* source, uint8_t* pixels, int width, int height) {
  BLImageCore scaled;
  bl_image_init(&scaled);
  BLSizeI size = {width, height};
  BLResult result = bl_image_scale(&scaled, source, &size, BL_IMAGE_SCALE_FILTER_LANCZOS);
  if (result == BL_SUCCESS) {
    BLImageData data;
    result = bl_image_get_data(&scaled, &data);
    if (result == BL_SUCCESS) {
      for (int y = 0; y < height; ++y) {
        memcpy(pixels + (size_t)y * width * 4,
               (const uint8_t*)data.pixel_data + y * data.stride, (size_t)width * 4);
      }
    }
  }
  bl_image_destroy(&scaled);
  return result;
}

BLResult retinue_bl_clear(RetinueBlendPainter* painter) {
  return bl_context_clear_all(&painter->context);
}

BLResult retinue_bl_clip_rect(RetinueBlendPainter* painter, double x, double y, double width, double height) {
  BLRect rect = {x, y, width, height};
  return bl_context_clip_to_rect_d(&painter->context, &rect);
}

BLResult retinue_bl_set_clip_rect(RetinueBlendPainter* painter, double x, double y, double width, double height) {
  BLResult result = bl_context_restore_clipping(&painter->context);
  if (result != BL_SUCCESS) return result;
  return retinue_bl_clip_rect(painter, x, y, width, height);
}

BLResult retinue_bl_save(RetinueBlendPainter* painter) {
  return bl_context_save(&painter->context, NULL);
}

BLResult retinue_bl_restore(RetinueBlendPainter* painter) {
  return bl_context_restore(&painter->context, NULL);
}

BLResult retinue_bl_translate(RetinueBlendPainter* painter, double x, double y) {
  BLPoint point = {x, y};
  return bl_context_apply_transform_op(&painter->context, BL_TRANSFORM_OP_TRANSLATE, &point);
}

BLResult retinue_bl_fill_round_rect(
    RetinueBlendPainter* painter,
    double x,
    double y,
    double width,
    double height,
    double radius,
    uint32_t rgba32) {
  if (radius == 0.0) {
    BLRect rect = {x, y, width, height};
    return painter->context.fill_rect(rect, BLRgba32(rgba32));
  }
  BLRoundRect rect = {x, y, width, height, radius, radius};
  return painter->context.fill_round_rect(rect, BLRgba32(rgba32));
}

BLResult retinue_bl_stroke_round_rect(RetinueBlendPainter* painter, double x, double y,
    double width, double height, double radius, double stroke, uint32_t rgba32) {
  BLRoundRect rect = {x, y, width, height, radius, radius};
  BLResult result = bl_context_set_stroke_width(&painter->context, stroke);
  if (result != BL_SUCCESS) return result;
  return painter->context.stroke_round_rect(rect, BLRgba32(rgba32));
}

BLResult retinue_bl_stroke_line(RetinueBlendPainter* painter, double x0, double y0,
                         double x1, double y1, double width, uint32_t rgba32) {
  BLLine line = {x0, y0, x1, y1};
  BLResult result = bl_context_set_stroke_width(&painter->context, width);
  if (result != BL_SUCCESS) return result;
  return painter->context.stroke_line(line, BLRgba32(rgba32));
}

BLResult retinue_bl_fill_polygon(RetinueBlendPainter* painter, const BLPoint* points,
                                size_t count, uint32_t rgba32) {
  return painter->context.fill_polygon(BLSpan<const BLPoint>{points, count}, BLRgba32(rgba32));
}

BLResult retinue_bl_stroke_circle(
    RetinueBlendPainter* painter,
    double center_x,
    double center_y,
    double radius,
    double stroke_width,
    uint32_t rgba32) {
  BLCircle circle = {center_x, center_y, radius};
  BLResult result = bl_context_set_stroke_width(&painter->context, stroke_width);
  if (result != BL_SUCCESS) {
    return result;
  }
  return painter->context.stroke_circle(circle, BLRgba32(rgba32));
}

BLResult retinue_bl_blit_prgb32(
    RetinueBlendPainter* painter,
    const BLImageCore* image,
    int target_x,
    int target_y,
    int target_width,
    int target_height, uint8_t alpha) {
  BLRectI target = {target_x, target_y, target_width, target_height};
  if (alpha != 255) {
    BLResult result = bl_context_set_global_alpha(&painter->context, alpha / 255.0);
    if (result != BL_SUCCESS) return result;
    result = bl_context_blit_scaled_image_i(&painter->context, &target, image, NULL);
    BLResult restored = bl_context_set_global_alpha(&painter->context, 1.0);
    return result == BL_SUCCESS ? restored : result;
  }
  return bl_context_blit_scaled_image_i(&painter->context, &target, image, NULL);
}

BLResult retinue_bl_copy_prgb32(
    RetinueBlendPainter* painter, const BLImageCore* image,
    int source_x, int source_y, int width, int height, int target_x, int target_y) {
  BLRectI source = {source_x, source_y, width, height};
  BLPointI target = {target_x, target_y};
  BLCompOp previous = bl_context_get_comp_op(&painter->context);
  BLResult result = bl_context_set_comp_op(&painter->context, BL_COMP_OP_SRC_COPY);
  if (result == BL_SUCCESS) {
    result = bl_context_blit_image_i(&painter->context, &target, image, &source);
  }
  BLResult restored = bl_context_set_comp_op(&painter->context, previous);
  return result != BL_SUCCESS ? result : restored;
}

BLResult retinue_bl_fill_circle_prgb32(
    RetinueBlendPainter* painter,
    const BLImage* image,
    int source_width,
    int source_height,
    int target_x,
    int target_y,
    int target_width,
    int target_height,
    double center_x,
    double center_y,
    double radius) {
  BLMatrix2D transform;
  transform.m00 = (double)target_width / (double)source_width;
  transform.m01 = 0.0;
  transform.m10 = 0.0;
  transform.m11 = (double)target_height / (double)source_height;
  transform.m20 = (double)target_x;
  transform.m21 = (double)target_y;

  BLPattern pattern;
  BLResult result = pattern.create(*image, BL_EXTEND_MODE_PAD, transform);
  if (result != BL_SUCCESS) {
    return result;
  }

  result = bl_context_save(&painter->context, NULL);
  if (result == BL_SUCCESS) {
    BLRectI clip = {target_x, target_y, target_width, target_height};
    result = bl_context_clip_to_rect_i(&painter->context, &clip);
    if (result == BL_SUCCESS) {
      BLCircle circle = {center_x, center_y, radius};
      result = painter->context.fill_circle(circle, pattern);
    }
    BLResult restore_result = bl_context_restore(&painter->context, NULL);
    if (result == BL_SUCCESS) {
      result = restore_result;
    }
  }

  return result;
}

BLResult retinue_bl_fill_a8_mask(
    RetinueBlendPainter* painter,
    const BLImageCore* mask,
    int target_x,
    int target_y,
    uint32_t rgba32) {
  BLPointI origin = {target_x, target_y};
  return bl_context_fill_mask_i_rgba32(
      &painter->context, &origin, mask, NULL, rgba32);
}

}
