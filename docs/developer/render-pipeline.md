# CPU rendering

A frame is a set of required products, not a promise to repaint every view.
The event owner supplies a presentation, size, resources and a writable
backing. The renderer must return both pixels and the geometry that makes
those pixels interactive.

![View updates, candidate input and rendering through frame acceptance](../images/render-ownership.svg)

## Display lists

[term:Display list]: #display-lists

The [UI program](../../src/ui/program.cppm) supplies a sequence of paint and
interaction steps shared by views of the same structure. The
[recorder](../../src/paint/scene.cppm) binds those steps to local operations,
ordered children, clips, resource reads and bounds. Moving a child changes
its placement. Unchanged child
commands can remain shared. Stroke coverage and positioned glyphs matter
even if an unexpanded path or text box looks empty.

An inset shadow is one local operation, not a separate surface. The painter
can draw soft rounded insets with linear edges and radial corners when the
fade fits inside the radius. Only the joins between patches align to device
pixels; layout and the outer silhouette stay fractional. Steep profiles and
fades that extend past the corners use sampled contours instead.

## Execution

1. A [view update](ui-invalidation.md) publishes immutable inputs.
2. Layout measures and places the active children. It can reuse geometry,
   interaction and local drawing separately.
3. The renderer compares accepted ink and determines the [backing's repairs](render-relocate.md).
   The [target compiler](../../src/paint/compiler_p.cppm) checks which
   operations can produce the requested pixels, then chooses direct drawing,
   [retained products](render-residency.md) or shared producers.
4. `retinue.compute` traces required outputs back through typed reads.
   A producer has one writer. Independent work can run on the cooperative
   executor. Waiting for an external result does not reserve a CPU worker.
5. The [Blend2D owner](../../src/paint/blend.cpp) issues ordered commands,
   participates in the work and joins borrowed lanes. The shared executor
   finishes geometry, temporary images and any newly admitted
   [run masks](render-residency.md#repeated-text-during-motion) before painting.
   Inside Blend2D,
   parallel lanes use a fixed stride for short or sparse batches. For dense
   batches with enough bands left to redistribute, each lane claims its next
   band before drawing the current one. This keeps edge state local and
   preserves painter order without a task per band. Completion and error
   checks precede publication.
6. The host accepts the result or drops it. A failed frame cannot replace
   the display, input map or accepted history. An idle host can now schedule
   [optional text coverage](render-residency.md#preparing-text-between-frames)
   independently of the frame.

## Timing

Measure from input through acceptance. A quick return from submission does
not establish that asynchronous raster work has finished. A wait interval
can include layout, raster work and scheduling delay. See
[benchmark interpretation](../../tools/benchmarks/README.md).
