# Resources and residency

Distinguish a source image, a required intermediate image and reusable pixels.
Only the last is an optional substitution for replay. A group with partial
opacity may require isolation to preserve the result, regardless of reuse.

## Eligibility

The [layer policy](../../src/paint/layers_p.cppm) combines local work and
coverage with demand and accepted history. Repeated repairs of dense, opaque,
pixel-aligned ink can justify a sample. A sample is not portable across
arbitrary scale, crop or subpixel phase. The source version must still match.

Only required isolation creates a new offscreen producer. On an optional
miss, the renderer paints directly. Once a placement has earned reuse,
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
A frame that only imports existing samples can share the accepted index
while all its sources remain live. When rebuilding the index, admit current
samples and new observations first, then carry forward earlier entries in
admission order while they fit. Hash bucket order never decides what stays.

Small rounded fills, strokes and circular shadows can repeat even when
their views have different content. The [primitive cache](../../src/paint/stamps_p.cppm)
matches the drawing parameters and fractional position, not the view identity.
Opaque shapes share an alpha mask across colors. Translucent shapes and
circular shadows retain their color. A clipped edge or a miss can always
draw directly. A small initial allowance grows with actual reuse in this
frame. Samples share the existing pixel budget with required images taking
priority. A scale change invalidates these samples.

Small [packaged symbols](assets.md#packaged-artwork) share this budget.
The key includes source identity, device dimensions and fractional position,
so moving an icon by whole pixels can reuse its sample. A vector can enter
an empty slot on first use. A resized bitmap needs repeated demand. A
downloaded thumbnail is already a size-specific rendition and does not
occupy a second slot here.

Use immutable graph reads to hold storage until completion. Rejected frames
do not train the cache. Clearing the cache establishes a boundary: an older
in-flight frame may finish without seeding it again. The [raster tests](../../test/paint/raster.cpp)
exercise both history and retirement.

## What to measure

Compare cold allocation and first use separately from repeated frames.
Inspect retained layer bytes, process memory and total frame time alongside
repaired area. A drop in area is not, on its own, evidence of lower CPU cost.
See [asset ownership](assets.md) for source and decoded image lifetimes.
