# Relocation And Raster Caching

Scrolling can expose a thin strip while most of the viewport is still visible.
The renderer can copy valid pixels for the overlap, then paint the strip.
That is a different decision from turning an expensive drawing into a reusable
image. Neither requires the view to choose a storage policy.

## Plan At Surface Scope

Only the final ordered scene knows what is behind and in front of a moving
item. A viewport declares its clip and content origin; a floating drawing
can also supply a candidate through its changed placement. The
[translation planner](../../crates/retinue-frame/src/sections/viewport.rs)
compares the previous and current contributors, their common backdrop,
ordering, placement, opacity and coverage. A stationary tooltip is not part
of the moving background: both its current footprint and the place where its
old pixels would land may need repair.

Clipping a curve can change its antialiased pixels even inside the overlap.
The planner compares visible crops in each drawing's local coordinates. For
a rounded fill or inset shadow, only differently clipped corners need repair;
the straight edges and interior can still move. A flat rectangular fill needs
no extra repair. For other primitives the renderer excludes the affected
primitive's visible footprint, and for an isolated opacity group with a changed
crop it excludes the group. Unrelated ink remains eligible for transfer.

There is a second clipping decision when the renderer paints those exceptions.
A scissor at the join between a corner and a newly exposed strip can cut the
same native curve twice. The output planner can cover touching repairs with
one rectangle when the extra area is small. This changes what is repainted,
not what the compositor is told changed.

## Validity And Damage

The [surface owner](../../crates/retinue-frame/src/surface/mapped.rs) tracks the
last **accepted** scene, not just the last completed draw. Three regions matter:

| Region | Relative to | Consumer |
| --- | --- | --- |
| Current damage | Last accepted image | Compositor |
| Target repair | Contents of the particular acquired allocation | Frame planner |
| Residual repair | Target after any proven copies | Physical draw passes |

The [output plan](../../crates/retinue-frame/src/surface/repair/output.rs)
checks both source and destination revisions. With a distinct mapping for the
accepted source, it can seed stationary pixels missing from an older target or
transfer a proven integer translation. It copies nonoverlapping source and
destination storage **before** entering Blend2D. If there is no residual repair,
there is no native paint pass. A missing or stale source falls back to drawing;
the renderer does not allocate a screen-sized snapshot to enable relocation.

A Wayland buffer may be read or written only while the host holds the
appropriate lease. X11 reports buffer age rather than an independently readable
source; an unknown age requires a full backing repair. Neither condition means
that the entire screen changed for presentation.
[Wayland buffer release](https://wayland.freedesktop.org/docs/html/apa.html#protocol-spec-wl_buffer-event-release)
and [surface damage](https://wayland.freedesktop.org/docs/html/apa.html#protocol-spec-wl_surface-request-damage_buffer)
are separate contracts.

## Selection And Memory

A scroll does not evict a reusable image just because copied pixels avoided a
draw this frame. The [surface product store](../../crates/retinue-frame/src/sections/products.rs)
tracks compatible source versions and local crops. An opacity group must be
isolated even if nothing is cached. For ordinary expensive ink, the
[optional producer](../../crates/retinue-frame/src/sections/equivalents.rs)
can run in spare capacity; the destination draws inline until matching pixels
are ready. In-flight readers keep the actual allocation alive.

Use the [workload matrix](../../tools/benchmarks/README.md) to compare complete
scroll gestures, including simultaneous item edits, multiple buffers and cases
where no source is available. Measure time, CPU, copied bytes and native repair;
repainting fewer pixels by itself does not establish a speedup. Compare the
result to a fresh draw of the same scene, and check presentation damage
separately against the last accepted frame.
