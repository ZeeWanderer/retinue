# Incremental Rendering

Incremental updates, command reductions and reuse-driven raster layers extend
[composition](ui-composition.md). Keep a full replay oracle and benchmark real
pages. Blend2D owns rasterization and its ordered worker queue.

## Existing Behavior

The scene reconciles stable keys. Style, layout algorithm and child-order changes
invalidate Taffy caches; paint revisions and presentation offsets do not. Taffy's
cached constraints avoid recomputing clean descendants. Paint signatures include
content revision, size and physical scale. Equal patches now skip projection too.

`update_subtree` replaces one owned description without rebuilding its siblings.
Taffy still propagates changed constraints. Compact preorder placement records
resolve dirty ranges and aggregate their ancestors; clean geometry and paint chunks
remain intact. Topology changes use a full projection. Full reconciliation remains
available as the correctness oracle.

Foundry uses scoped content replacement when its virtual window changes, and offset
patches within that window. The viewport declares its clip and content origin. The frame runtime, not the
page, decides whether source pixels or reusable images can satisfy a repair.

## Input Diffing

Separate identity from inputs and from resource generations. An element's key
answers which instance survives; equal inputs answer what can be reused. Do not
hash closures or recursively compare entire domain objects each frame. Apple
describes updates in terms of identity and dependency changes, not a public
general-purpose tree-diff algorithm. [SwiftUI performance](https://developer.apple.com/videos/play/wwdc2023/10160/)

| Changed input | Invalidation |
| --- | --- |
| Layout style, measured text/font, intrinsic image size, child order | Layout and dependent placement; paint when local dimensions change |
| Color, selection, timer text in a fixed box, image pixels of unchanged size | Paint/resource revision only |
| Scroll or presentation translation | Placement, clipping, visibility, hit regions and display damage |
| Hit/semantic state | Interaction/accessibility; paint only if a visual changes |
| Physical scale | Geometry resolution, glyphs, image derivatives and eligible rasters |

Custom measurement must expose every changing input or a revision covering those
inputs. Function identity alone cannot represent captured or external state.
Custom paint has the same obligation through `retinue_render::PaintKey`. Unknown dependencies use
conservative invalidation; an optimization hint never makes unknown state safe.

Layout is not simply "mark every descendant dirty." A changed child's size can
resize ancestors or move siblings. Constraints flow down and measured sizes flow
up. Clean children receiving unchanged constraints can reuse layout. Independent,
tightly constrained regions can stop propagation, but only when the parent does
not depend on their changing measurements. Flutter documents these boundaries;
Taffy's cache already handles constraint reuse in our tree.
[Flutter layout](https://docs.flutter.dev/resources/inside-flutter),
[Taffy custom trees](https://docs.rs/taffy/0.12.2/taffy/#low-level-api)

Update discipline:

1. Use scoped rebuild boundaries with comparable inputs or immutable description
   identity. Unchanged descriptions skip construction/reconciliation, not necessary
   layout when a parent supplies different constraints.
2. Track dirty roots and reasons. Coalesce overlapping roots; reuse clean siblings.
   Adjacent ranges can have different parents and must retain their own ancestry.
   Keep custom layout conservative until measurement dependencies are explicit.
3. Retain local geometry and separate placement/clip properties. Scroll updates
   update those properties rather than re-reading every Taffy node. Resolve the
   same properties for paint, input, captures and accessibility.
4. Test against a fresh full tree: changed intrinsic sizes, wrapping, parent resize,
   reparenting, reorder, resource replacement, hidden nodes and interrupted motion.

Do not add a global reactive state system or duplicate Taffy's layout algorithms.
The dependency contract matters more than a sophisticated general tree diff.

## Moving Cached Pixels

Keep three concepts separate: changed content, required raster repair, and changed
screen pixels. Moving unchanged content changes the last without necessarily
changing the first two. This distinction is also explicit in Chromium's compositor.
[Chromium compositor](https://chromium.googlesource.com/chromium/src/+/main/docs/how_cc_works.md)

A scroll can read pixels from a distinct backing that still contains the accepted
frame. The [translation proof](../../crates/retinue-frame/src/sections/viewport.rs)
compares contributor identity, placement, opacity, clipping and order in both
scenes. Stationary foreground ink and changing items need repair even inside
the moving area. There is no per-row framebuffer to maintain. Without a valid
source, the runtime draws into the acquired target using its own history.

An isolated image is a separate resource. Overlapping children with group
opacity must be composited before applying opacity; an expensive drawing need
not become an image unless producing and reusing one pays off. See
[raster planning](render-pipeline.md#raster-planning).

## Target Repair

Keep this sequence explicit: frame changes, pending damage, acquired-buffer
history, repair regions, rendering, presentation. Current damage describes the change from the last accepted scene. The
[target's repair](../../crates/retinue-frame/src/surface/repair.rs) includes
intervening changes missed by the acquired buffer. Never report the latter as compositor damage just because
an older buffer required more repair.

`Damage::union` preserves gaps. `damage::Region` normalizes overlapping rectangles into
disjoint coverage, so translucent draws cannot be applied twice. Excessively
fragmented invalidations use bounded conservative tiles; this is a storage/work
bound, not a tuned repaint-cost heuristic. Intersections used for clipping never
expand coverage. Use `bounds()` only when a bounding rectangle is actually needed.

Set the target repair with `Painter::repair`. Prepare layout, programs and caches
once, then submit through one target context and finish once. Playback skips
nonintersecting instances and commands; the backend clips each surviving draw to
the active disjoint regions. External paint callbacks still execute once per
source occurrence, not once per damaged rectangle. Scoped clips and translations
must preserve target repair.

Blend2D chooses horizontal bands from target dimensions and worker count, not
from our damage rectangles. Its workers process interleaved bands and skip
irrelevant commands. Geometry jobs use a separate shared job index. These are
not reasons to repaint entire horizontal bands or merge separated dirty areas.
Verify the pinned `raster_context.cpp` and `worker_proc.cpp` when upgrading; see
[Blend2D multithreading](https://blend2d.com/doc/multithreaded-rendering.html).

Chrome still recorded during paint must invalidate both old and new layout
envelopes when resized. A previous recorded program cannot predict the bounds of
new commands. Prefer declaring size-dependent paint before damage planning.

Use the [frame benchmarks](../../tools/benchmarks/README.md) to measure preparation and issue through completion. A backend thread count of one still uses the queued path; it is not the Blend2D synchronous backend.

## Draw-Tree Optimization

Keep local drawing identity separate from its placement. The SDK records a
[section](../../crates/retinue-ui/src/drawing/layers.rs) at its natural size.
When a keyed section departs, the [frame runtime](../../crates/retinue-frame/src/sections.rs)
can reuse its last displayed ink with a new opacity or clip. The removed view
does not handle input or run again to produce its exit.

The physical planner projects repair into the mounted scene before considering
image reads. Transparent or clipped-out work does not demand an isolation
image. Optional images have a separate budget; without a matching finished
image, ordinary ink draws in painter order. See
[optimizer ownership](render-pipeline.md#optimizer-ownership).

## Validation Order

Compare a repaired frame against a fresh draw of **the same scene**. Exercise
unchanged input, translation, insertion, reorder and simultaneous content
edits. Rotate distinct target buffers and test with and without a valid source.
Verify reported compositor damage against the last accepted image separately.
Use complete interaction timings, native completion and peak memory to judge
an optimization; lower replay counts alone are not a performance result.
