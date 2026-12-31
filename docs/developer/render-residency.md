# Resources and residency

Distinguish a source image, a required intermediate image and reusable pixels.
Only the last is an optional substitution for replay. A group with partial
opacity may require isolation to preserve the result, regardless of reuse.

## From a mask to a draw

Consider an image fitted inside a circular slot in a scrolling list.
The [recorder](../../src/paint/scene.cppm) keeps the image, its fitted
rectangle and the stencil, even across translated child views. It does
not allocate a surface for the mask.

The [target compiler](../../src/paint/compiler_p.cppm) can issue one
patterned circle when the bitmap is concentric, the mask is opaque, and
the sampling and clip permit it. A fractional image edge with visible
texels needs independent image and mask coverage. A viewport cutting the
group also needs the general operation: apply the mask, then composite
through the viewport. A narrow repair alone does not change that choice.

## Direct replay

A view can wrap a single child without changing its drawing. When recording
a placement, the recorder inherits the child's replay target if the intervening
placement has no offset, clip, mask, opacity change or possible capture.
Each placement needs only one link, even for a deep stack of wrappers.

The [renderer](../../src/paint/blend.cpp) checks for a compiled binding
before following that link. The original child still owns the drawing.
[Damage comparison](../../src/paint/changes.cpp) and product selection
see the full hierarchy, so an opaque child can become a cached image on a
later frame without recording its parents again.

When many disjoint rectangles need repair, the renderer can revisit a long
list under several clips. On a repeat visit it groups consecutive operations
by their combined bounds. Each clip skips groups it cannot touch, without
reordering translucent draws or changing which pixels need repair. This
[range index](../../src/paint/compiler_p.cppm) lasts for one target, not
for the lifetime of the artwork.

## Eligibility

The compiler combines local work and
coverage with demand and accepted history. Repeated repairs of dense, opaque,
pixel-aligned ink can justify a sample. A sample is not portable across
arbitrary scale, crop or subpixel phase. The source version must still match.

The normal response to an optional miss is to draw directly. When several
placements need the same complete opaque fragment in this frame, the
compiler can instead share one producer. It compares the work saved with
the cost of producing, joining and reading that image. A mandatory group
needs no such justification.

Repeated repairs can also earn a capture without another producer. Here
the compiler checks later operations in its list and in enclosing lists.
If none can touch the repaired rectangle, the renderer can copy the final
pixels after Blend2D finishes. The copy owns its storage; it never borrows
the host backing across presentations. Both the proof and the copy have
per-frame limits. An overlap or exhausted budget leaves the direct result
alone.

A single source can appear at the same position under two different clips.
The renderer resolves each placement using its inherited clip, not the
damaged portion of this frame. It looks up the resulting image by source,
relative origin, pixel dimensions and scale. Opacity applies when compositing.
A frame that only imports existing layers can share the accepted index
while its sources remain live and fit the budget. Updating repeat counts
or preparing a text mask doesn't require copying the layer index. The
same presentation ticket still accepts all three together.
When rebuilding the index, admit current
samples and new observations first, then carry forward earlier entries in
admission order while they fit. Hash bucket order never decides what stays.

Small rounded fills, strokes and circular shadows can repeat even when
their views have different content. The [primitive cache](../../src/paint/stamps_p.cppm)
matches the drawing parameters and fractional position, not the view identity.
Opaque shapes share an alpha mask across colors. Translucent shapes and
circular shadows retain their color. A clipped edge or a miss can always
draw directly. A small initial allowance grows with actual reuse in this
frame. Replaying a primitive through several damage rectangles does not
count as multiple consumers. Samples share the pixel budget with required images taking
priority. A scale change invalidates these samples.

The first lookup checks one slot. Once a draw reuses a sample from an
earlier presentation, a collision can check up to seven more slots in
the same table, stopping at the first vacancy. This lets recurring positions coexist without
searching on every miss during continuous motion. Before replacing a
resident sample the renderer also checks for an existing displaced copy.
Every hit must match the full key and pixel dimensions.

For a soft inset on a large rounded rectangle, the renderer can store
the four curved corners in one small image. It draws the straight edges
with linear gradients, so the image doesn't need space for the card's
interior. Only whole device pixels are removed between corners. If the
reconstructed joins land on different pixels, or the viewport cuts
through the sample, the renderer draws the corners directly.

Small [packaged symbols](assets.md#packaged-artwork) share this budget.
The key includes source identity, device dimensions and fractional position,
so moving an icon by whole pixels can reuse its sample. A vector can enter
an empty slot on first use. A resized bitmap needs repeated demand.
An ordinary thumbnail is already a size-specific rendition. If the same
bitmap is repeatedly drawn through a circular mask, the renderer can
reuse the masked result. This requires the same pixel generation, fit,
radius and fractional position, with linear sampling. Copies of an image
keep its generation across scene rebuilds. Decoding a replacement or
resampling to a new size creates a new generation, even if the allocator
reuses an address. The stamp retains neither the original scene nor the
source pixels.

## Reuse within a frame

When a grid changes width, many badges can share a fractional position
for just one frame. Keeping every position would evict images the next
frame still needs. Once the allowance for new resident samples runs out,
the renderer can instead prepare a temporary image or mask for repeated
ink under the same repair rectangle. A single worker or a full temporary
budget falls back to direct drawing.

If a second draw actually needed a temporary image, the next frame can
prepare it on the first draw. The hint identifies a [mounted drawing
instruction](../../src/ui/layout.cpp) and the kind of ink it used. It can
survive a move, but never authorizes reading old pixels. The renderer
checks the current position, dimensions and drawing parameters for every
reuse. Both the sample bounds and the image producer use the same 24
fractional device bits as the key. The first draw to populate a slot
cannot bias later images with its own floating-point rounding error.

Only presentation publishes the hints. If the second draw disappears,
the renderer stops guessing. It needs two consecutive frames with a
real repeat before it predicts that site again. A repeat that the
resident cache can handle does not renew the prediction.

The [batch executor](../../src/paint/blend.cpp) prepares these sources
alongside Blend2D geometry. Each batch waits for its source pixels before
painting, even when Blend2D flushes internally or the batch has no geometry.
The images remain valid through the last read and never enter the next
frame's cache or earn additional resident admissions.

## Repeated text during motion

Two independently laid-out labels can have identical ink. For example,
the same quantity can appear on many cards. The renderer can reuse one
[alpha mask](../../src/paint/run_masks_p.cppm) for the whole run, even
across different opaque colors. It compares the actual font face, size,
glyphs, positions, scale, mask dimensions and fractional placement.
A hash match alone never selects pixels. Both direct and prepared text
use 32 fractional bits for the device origin. This removes arithmetic
noise after scaling without aligning text to whole pixels or changing
layout and caret positions. Clipped ink, multiple runs,
rich text and translucent colors use direct drawing.

On a changing scene, sustained demand earns a mask in the same worker
batch as temporary primitives. Each draw keeps its position in painter
order. Unlike temporary primitives, these masks can survive presentation
within the existing pixel budget. They retain no paragraph or scene.
The renderer checks for repeated positions both within a frame and
across consecutive presentations before reducing the probe rate.
When positions rarely repeat, a small sample of labels tests whether
to resume full lookups. That sample cannot authorize a draw. Rejected
frames do not change either decision.

## Preparing text between frames

After repeated complete repairs of the same scene, the [frame pump](../../src/session/pump.cppm)
can offer a bounded batch of opaque, single-run labels to the shared executor.
The [coverage job](../../src/paint/coverage_p.cppm) owns no window buffer.
Another frame can start without waiting for it. The job can overlap layout
and yields between labels when raster work arrives. Only completed coverage
for the same scene and position is eligible, and only when the complete
ink fits the clip. A new layout or a partial repair cannot use that
scene-specific result, but can still reuse an exact run mask.

If the job yields partway through a batch, the next frame can use the
finished labels. If it yields before finishing any, the renderer skips
one idle opportunity before trying again. Repeated interruptions double
that delay up to eight opportunities. The frame pump does not wake up
to retry. Required draws continue to use the original glyph runs.

The [product index](../../src/paint/products_p.cppm) and immutable graph
reads hold storage until completion. Rejected frames
do not train the cache. Clearing the cache establishes a boundary: an older
in-flight frame may finish without seeding it again. The [raster tests](../../test/paint/raster.cpp)
exercise both history and retirement.

## What to measure

Compare cold allocation and first use separately from repeated frames.
Inspect retained layer bytes, process memory and total frame time alongside
repaired area. A drop in area is not, on its own, evidence of lower CPU cost.
See [asset ownership](assets.md) for source and decoded image lifetimes.
