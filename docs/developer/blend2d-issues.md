# Blend2D Integration Issues

These experiments used the [Blend2D development revision](https://github.com/blend2d/blend2d/tree/dae2d66b03e1561cbb4e3feff009b43517a6521f).

## Integer Translation and Conic Stroke Coverage

Stroking a rounded rectangle at its final coordinates can produce a different
edge pixel than translating the context by an integer and stroking the same
rectangle. This also occurs with Blend2D alone, without Retinue's renderer.

On a transparent 220 x 180 PRGB32 image, use these calls in two fresh contexts:

```cpp
ctx.clip_to_rect(BLRectI{5, 6, 190, 160});
ctx.set_stroke_width(1);
if (translated) ctx.translate(-9, -7);
ctx.stroke_round_rect(BLRoundRect{translated ? 20.5 : 11.5,
                                 translated ? 92.5 : 85.5,
                                 109, 35, 7.5, 7.5},
                      BLRgba32(40, 230, 90, 153));
ctx.flush(BL_CONTEXT_FLUSH_SYNC);
```

At pixel (119, 92), the premultiplied green byte is 8 with final coordinates
and 9 with the translated context. Neither draw reports an error. This is a
coverage-rounding difference, not missing geometry. Retinue's equivalence test
keeps the scene without the inset shadow byte-exact and checks the shadow
separately.

## Fractional Mask Positioning: Missing Support

**Symptom:** a mask cannot be drawn at a fractional pixel offset. This
restriction applies to mask draws, not to Retinue's native glyph runs.
With a valid, visible A8 mask and target, this illustrates the failing case:

```cpp
ctx.translate(0.0, 0.5);
BLResult result = ctx.fill_mask(BLPointI(0, 0), mask, BLRgba32(0xFFFFFFFF));
// Pinned implementation returns BL_ERROR_NOT_IMPLEMENTED.
```

The [mask dispatch][mask-transform] implements the pixel-aligned path; fractional
placement and more general transforms reach explicit TODOs.

**Current workaround:** keep animation state fractional but snap displayed scroll
origins to physical pixels. Paint and hit testing share that origin.
Rasterize fonts/assets at the final scale instead of scaling the context transform.

**Upstream:** ask about transformed mask support; do not report it as a regression
without evidence of a previously supported version.

## Color Glyph Runs: Capability Gate

The original experiment used native Blend2D glyph runs and restricted the
font set to static outlines. For the current integration see [text shaping](../../src/paint/text.cpp)
and [glyph submission](../../src/paint/blend.cpp). Reference overlays can use host color emoji;
prefer a compatible monochrome outline for a missing glyph, or the primary
face's missing-glyph box. Do not discard the rest of the line or add a second
rasterizer. This is an integration limitation, not a reported upstream bug.

In the 0.21.3 control, bypassing the validator, a positioned U+1F600 glyph
from Noto COLRv1 opened, submitted and finished successfully but left a
transparent target unchanged. The same native bridge and target painted the
monochrome Symbola outline. The check is conservative at face granularity;
this result does not show that every glyph in a mixed font lacks an outline.

On a Blend2D update that adds native color glyph rendering, test a mixed
text/emoji run with a real color font: check color pixels, face/index selection,
editor advances and queued draw lifetime. Relax restrictions only for formats tested end to end. Successfully opening a color font does not establish color rendering.

[mask-transform]: https://github.com/blend2d/blend2d/blob/dae2d66b03e1561cbb4e3feff009b43517a6521f/blend2d/raster/raster_context.cpp#L3694-L3709
