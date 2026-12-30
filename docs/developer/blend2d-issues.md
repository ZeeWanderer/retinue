# Blend2D Integration Issues

## Clipped Circle Coverage

On [Blend2D dev 7a7a771](https://github.com/blend2d/blend2d/tree/7a7a771868829477787392220e5e2f8c2885d3ff),
an integer repair clip can change antialiased coverage inside the clip.
Use two fresh transparent 128 x 96 PRGB32 images. In one context set
`clipped` to false; in the other set it to true:

```cpp
ctx.clear_all();
if (clipped) ctx.clip_to_rect(BLRectI{33, 16, 3, 48});
ctx.fill_circle(BLCircle{40, 40, 20}, BLRgba32(0xffffffff));
ctx.flush(BL_CONTEXT_FLUSH_SYNC);
```

At (34, 20), the full draw yields `0x23232323` and the clipped draw
yields `0x22222222`. Four pixels inside the strip differ by one level.
This reproduces with native thread counts 0, 1 and 3, without Retinue's
executor. The [repair tests](../../test/paint/raster.cpp) allow one level
per channel only at partially covered edges inside the repair region.
The full-frame comparison between direct and masked circles stays exact.

## Fractional Mask Positioning: Missing Support

**Symptom:** a mask cannot be drawn at a fractional pixel offset. This
restriction applies to mask draws, not to Retinue's native glyph runs.
With a valid, visible A8 mask and target, this illustrates the failing case:

```cpp
ctx.translate(0.0, 0.5);
BLResult result = ctx.fill_mask(BLPointI(0, 0), mask, BLRgba32(0xFFFFFFFF));
// This revision returns BL_ERROR_NOT_IMPLEMENTED.
```

The [mask dispatch][mask-transform] implements the pixel-aligned path; fractional
placement and more general transforms reach explicit TODOs.

**Current workaround:** [primitive samples](../../src/paint/blend.cpp)
include the fractional position in their coverage. The renderer places
each mask at an integer device origin with the context transform reset.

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

[mask-transform]: https://github.com/blend2d/blend2d/blob/7a7a771868829477787392220e5e2f8c2885d3ff/blend2d/raster/raster_context.cpp#L3682-L3705
