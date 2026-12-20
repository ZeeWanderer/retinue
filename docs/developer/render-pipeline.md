# Render Pipeline

WFGUI and both in-game overlays use the same renderer. Applications describe
content and interactions in Rust. The UI SDK lays them out and records paint;
the renderer prepares resources, repairs the target, and executes Blend2D
commands. Only the host presents the finished buffer.

## Renderer Compatibility

**Pixel-perfect reproduction of the previous renderer has never been a
requirement of the replacement architecture.** The reference is the authored
screen: its content, visual hierarchy, interaction and motion.
The old renderer's rounding, antialiasing and cache-dependent edge colors are
implementation choices, not specifications. Compare captures to find missing
content or visible regressions; do not design a layout, clip or replay path
solely to make those captures byte-identical.

For example, nesting two translations must not move a card differently from
applying their sum. Compose authored placement before sampling and test hits in
layout coordinates. A raster copy requires an integer displacement; that is a
condition for using the optimization, not a reason to snap the layout.

Check incremental rendering against the **new renderer's own** fresh output.
A stale label, accumulating blend, visible seam, or hit target from a rejected
frame is a bug, regardless of what the previous renderer did. Use exact
assertions where the operation promises exactness, such as a byte copy or
preserving pixels outside a write region. Judge performance on complete
screens and interactions, not on each intermediate architectural change.

## Replacement Architecture

The reference is the render dependency graph used by Unreal's 3D renderer.
The useful analogy is its preparation of expensive rendering work, not how
Slate draws a widget on a GPU. The GUI and overlay renderer separates two questions.
**What changed?** A retained
program tracks which measurements, placements, drawing and hit regions depend
on an input. **What must run?** For each surface update, a separate plan starts
from the required outputs and follows their reads back to their producers.
Changing a hit region can require a host update without drawing a pixel.
Conversely, acquiring an old buffer can require repainting pixels even though
no view changed.

For example, overlapping controls fading as a group need an isolated image so
opacity is applied once. The plan may read an equivalent image that's already
ready; otherwise it must produce one. It need not wait for a cache entry that
is still being built. Readers keep the image alive until their work completes.
Completing that work does not mean the host accepted the frame.

A pass, a resource version, a memory allocation, and a scheduled task are
different things. A single pass can produce several versions; importing one
does not make the others available. Two independent passes may become
dependent if both write the same bytes. The compiler can assign them distinct
storage or order those accesses. Scratch reuse needs proof that the *actual
readers* finished, not just that their pass comes earlier in a list. Displayed
buffers remain subject to the compositor's separate release event.

The desktop shell and both overlays use the same
[pass planner](../../crates/retinue-frame/src/physical.rs). A repeated desktop
child gets one request covering its visible placements. Two fading groups
with the same source and local crop read one image, even on a cold frame.
The shell mounts the page and rails as child programs; a placement change does
not require recording their ink again. Queued hosts submit the resulting [physical passes](../../crates/retinue-frame/src/physical/schedule.rs)
to one bounded CPU pool. Independent images can finish concurrently. The
destination starts after its required images finish, holding their storage
through the native fence. The Wayland host publishes candidate hit targets
only after accepting the corresponding frame or committing an input-only change.

For optional raster reuse, placement is not producer identity. A self-contained
preferred recording can be sampled as one unit; an external slot or opacity
group cannot be flattened into it. The surface observes actual repair demand
independently of the number of images it can retain. Multiple placements of the
same recording can share one image **within a pass**, even if the recording
changes on the next frame. Speculation for **later frames** requires demand in
distinct issues. Multiple opacity passes in one issue count only once.

## From A View To Pixels

1. An observed change invalidates the affected view. The retained instance graph
   preserves keyed identity and applies placement, paint, and interaction updates.
2. A paint program records commands in local coordinates. Its instances bind
   placement and clips. Translating an instance need not rebuild its commands.
3. The acquired target's history and any pixel relocation determine the repair.
   The frame runtime binds images for the remaining repair. An isolated group
   requires its image before composition; optional work can also draw inline.
4. Intersecting commands replay in painter order; current-frame damage is submitted to the
   compositor separately. Another buffer's valid pixels cannot be assumed.

An opaque rectangular fill can replace earlier work. Inside one recording, the
[lowerer](../../crates/retinue-ui/src/lowering/programs.rs) can drop the previous
fill or clip it to a single remaining rectangle. Across recordings, the
[visibility pass](../../crates/retinue-frame/src/sections/visibility.rs) works
backwards through mounted layers before requesting images. It removes fully
covered reads and clips fills only when a single rectangle remains. An image
still needed elsewhere keeps its producer. Raster selection and replay use
the same clips. Native callbacks stop the backwards analysis.

The [frame runtime](../../crates/retinue-frame/src/sections/issue.rs) can skip
initializing pixels covered by a proven overwrite. A rounded outline, a
translucent group or an ink bounding box alone is not proof. None of this
reduces the repair owed to the acquired buffer or the damage sent to the compositor.

## Ownership And Feedback

![From keyed instances to a presented buffer: the scene projection feeds input and paint; paint feeds both damage evidence and drawing. Input feeds back into application state, and presentation feeds back into surface history.](../images/render-ownership.svg)

Arrows carry data, not thread switches. The upper half shows a WFGUI page using
the [control host](../../apps/wfgui/src/presentation/controls/mod.rs). The lower
half shows the queued, leased-buffer path. Two distinctions matter:

- **Local identity is not world placement.** A card can keep its key, local
  layout and paint program while its screen position, effective clip and order
  change. Input needs hit bounds and order; it does not need paint commands.
- **Accepted content is not an allocation.** The [mapped surface](../../crates/retinue-frame/src/surface/mapped.rs)
  remembers the last accepted scene. The [repair journal](../../crates/retinue-frame/src/surface/repair.rs)
  determines what is missing from this particular target. Its repair can be
  larger than the damage reported to the compositor. A completed but rejected
  submission establishes neither a displayed scene nor valid input.

The front end is not identical across hosts. The [desktop shell](../../apps/wfgui/src/presentation/shell/mod.rs)
composes chrome, the active page and the right rail; Foundry and Settings supply
their own page frames. [Evaluate](../../apps/poe2companion/src/presentation/evaluate/panel.rs)
uses panel layout to record paint sections and populate its own hit targets.
The [Warframe overlay](../../apps/wfcompanion/src/presentation/renderer.rs)
places relic or kiosk artwork below transient content using
[mounted programs](../../crates/retinue-frame/src/sections/mounts.rs).
The base stays a drawing program, not a screen-sized image. A child can be
placed twice without copying its commands or clearing the target twice.
Optional raster caching is a runtime decision. Group opacity and inset
shadows require isolation even when the cache is empty. Consecutive fills of
the same rounded shape and its inset shadow form one source. A clip, different
outline or intervening image ends the sequence. The shadow's translucent bands
combine with the local fills before the result blends once with the background.
Otherwise a partial repair could round differently from a full
repaint. A small inset effect is painted in its own coordinate space, so
scrolling changes the visible part without producing a different image.
Large effects and opacity groups retain their exact crop.

Both overlay hosts can reuse a finished isolation image with the same source
version and local crop. The [surface index](../../crates/retinue-frame/src/sections/products.rs)
is scoped to the mapped surface. Separately, a repeated repair covering a
bounded drawing can nominate an [optional image](../../crates/retinue-frame/src/sections/equivalents.rs).
Only a demanded pass considers these alternatives. It first binds finished
images by ink version and local crop. If enough full reads remain to cover the
cost of production and blitting, the pass builds one image on its own workers.
Partial reads do not justify a build, but use the same image once selected.
The image can be transient when the retention index is full.
Otherwise the pass draws directly. A speculative producer uses spare capacity;
the current frame never waits for it.
An unrelated nomination cannot evict an image selected by a live program.
After that program retires, the pixel allocation stays charged until its
last native reader releases it.
This applies to recorded ink, not arbitrary native callbacks or whole screens.

## Following A Row Crossing

A row entering a virtual grid changes membership, not just the scroll offset.
Follow the data through its readers to see which work scales with the **changed
rows** and which still scales with the **mounted viewport**.

| Output | What a structural update publishes | Who reads it |
| --- | --- | --- |
| [Keyed view instances](../../crates/retinue-ui/src/ir/graph.rs) | Entering and exiting identities; surviving instances retain their state. | Scene layout and paint bindings. |
| [Scene projection](../../crates/retinue-ui/src/scene/retention.rs) | Dense, ordered geometry and placement records. Restoring a clean subtree skips recording its paint but still copies its records, fixes indices, and updates world positions if it moved. | Named geometry queries, paint placement, and input bounds. |
| [Paint frame](../../crates/retinue-render/src/frame.rs) | Ordered instances and groups referencing retained local paint programs. A new placement is not a new program. | Damage computation and renderer preparation. |
| [Input targets](../../crates/retinue-ui/src/ir/graph/input.rs) | The graph normally publishes targets for its router. WFGUI's [control host](../../apps/wfgui/src/presentation/controls/mod.rs) instead binds page and rail actions to scene geometry and owns their hit testing, capture, and focus. | The router that actually dispatches the event. |

For a scaling investigation, hold the viewport and gesture fixed. Count
entering and surviving items separately, then count what each reader consumes.
Time those stages on the same frame: the cost of restoring records is already
included in geometry time. Compare whole frames before changing ownership.

## What An Update Invalidates

| Scenario | What stays valid | What the implementation still visits |
| --- | --- | --- |
| Idle desktop, no damage or ready work | Last presentation and active views | The [desktop host](../../crates/retinue-ui/src/desktop.rs) can return before preparing a scene or leasing a buffer. A timer deadline is an input, not an unconditional redraw. |
| Scroll, same mounted cards | Keyed membership, local paint programs and unaffected local layout | [Incremental projection](../../crates/retinue-ui/src/scene/projection.rs) walks a moved ancestor's descendant range to resolve absolute placement and clip. No structural restore is necessary. The input owner still needs current hit geometry. |
| Row leaves or enters | Surviving keys and local programs | A [small ordered removal](../../crates/retinue-ui/src/ir/graph/removal.rs) validates one outlet, visits detached branches and their ancestors, and keeps surviving branches. Bulk removals, insertions and mixed edits validate the active topology. Both paths publish dense scene order. |
| New target buffer, same logical content | Layout and paint descriptions | The target may contain older pixels. The surface planner uses buffer history, not scene dirtiness alone, to determine repair. A new or incompatible history can require a full repaint. |

The [listing grid](../../apps/wfgui/src/presentation/listing/grid_view.rs)
already positions cards on a content canvas and sets one offset on its viewport.
Local coordinates, subtree-relative storage indices, and pixel relocation solve
different problems: moving a viewport changes placement, inserting a sibling
can shift indices without moving any pixels, and reusing pixels depends on
what is actually in the acquired buffer.

A shared [translation property](../../crates/retinue-render/src/properties.rs)
is not a retained group placement. Patching it resolves descendant transforms
and clips, collects the affected instances, and updates their screen-space
bounds in the [paint frame](../../crates/retinue-render/src/frame.rs). This is
useful for sharing dependencies, but making a viewport the parent of every
card does not by itself make scrolling constant work. The [geometry reader
experiment](../../tools/benchmarks/README.md#shared-ui-workloads) separates
this publication cost from recording, rasterization and hit testing.

The representation boundary to watch is **keyed local state versus ordered
screen-space output**. A single row edit becomes a viewport-wide operation
because preorder indices, parent and subtree ranges, paint ranges, and resolved
world geometry are published together. The paint frame then builds its own
key-to-position index. Further downstream the shell mounts those page programs and the surface
compares the resulting ordered scene with the last accepted one. These are separate
operations with different validity rules; reducing one traversal does not
remove the others.

These are the reader contracts, independent of the storage scheme:

| Edit | Geometry and input | Paint and presentation |
| --- | --- | --- |
| Recolor | Unchanged clipped ink bounds need no geometry update. A change in visible bounds propagates to ancestors. | A changed program still damages pixels. |
| Translate | Keep identities and precedence. Update world bounds and inherited clips, including for a stationary pointer. | Reuse local programs; place them at the new origin. Account for both old and new coverage. |
| Insert | Publish new keys and their hit precedence. Existing siblings need new world geometry only if the layout or an inherited property changed. | Insert programs at the correct painter positions and update containing group ranges. |
| Remove | Retired keys stop resolving in the new publication. Previous positional references cannot silently retarget another control. | Stop replaying the removed instance. Its old pixels still belong to surface history until repaired. |
| Reorder or reparent | Keep surviving identities; update precedence, ancestry, inherited clips and hit policy as applicable. | Preserve overlap order and group membership. Equal bounds and programs do not imply equal pixels after reordering. |

Not all geometry readers can be switched to a key lookup. The
[scene API](../../crates/retinue-ui/src/scene/mod.rs) offers both a keyed lookup
and an ordered slice. The [SDK input router](../../crates/retinue-ui/src/ir/graph/input.rs)
can patch by projection index **only from the immediately preceding geometry
revision**. WFGUI's control host instead looks up actionable bounds by key;
[Foundry](../../apps/wfgui/src/presentation/foundry/composition.rs) also lazily
enumerates the ordered slice when its list of controls is requested.
A different storage layout would need to preserve enumeration and detect
stale positional references, not just make insertion cheaper.

To investigate a change, trace one stable frame, one move and one structural
edit through the same readers. Count identities created, solves, existing
records visited and commands replayed separately. Check both the page trace
and the whole-host path: a page paint benchmark cannot observe the mounted window, buffer history or compositor. Preserve painter order, hit order,
old and new damage, and target validity when comparing alternate designs.

## Optimizer Ownership

A view declares painter order, clip, placement and group opacity. It does not
choose between repainting, copying and sampling. Each decision belongs to the
stage that can prove both its validity and its cost:

| Decision | Evidence | Result |
| --- | --- | --- |
| [Lower recorded ink](../../crates/retinue-ui/src/lowering/programs.rs) | Source revision, local recording and child slots | Keep unchanged ink; remount children where their placement changed. |
| [Plan backing reads](../../crates/retinue-frame/src/surface/repair/output.rs) | Target history, a distinct accepted source, matching paint order and coverage | Copy proven pixels and send the residual repair to drawing. Without a valid source, repair the target directly. |
| [Bind required images](../../crates/retinue-frame/src/sections/issue.rs) | Repair intersects a group with an isolation requirement | Read a matching finished image or schedule its producer before the destination. |
| [Select optional rasters](../../crates/retinue-frame/src/sections/equivalents.rs) | Current and prior reads of bounded ink, its version and crop, available space | Import finished pixels, share one build within the pass, or draw inline. Predictive work runs separately. |

## Raster Planning

Moving pixels and caching drawing are independent. During a scroll, copied
content can contain an expensive decoration without losing its reusable image:
the [product store](../../crates/retinue-frame/src/sections/products.rs) tracks
consumers and readers, not just blits in the latest frame. An exposed strip can
still use that image. A successful native finish releases a reader; only the
host can accept the new surface contents. See [relocation and repair](render-relocate.md).

The [input placement API](../../crates/retinue-ui/src/input/placement.rs)
is independent of the page and of raster caching. A retained subtree publishes
named hit geometry in its own coordinates. Its parent binds actions at the
subtree's position in paint order, using its translation and clip. A move
shares the local geometry table; it does not transfer focus or pointer capture.
Paint-only changes can also keep the table. Check the scene's input revision
and the published set of named controls; an unchanged clip does not prove
that the same actions are still mounted.
The page still publishes visible controls to its router. It owns modal hit
order, keyboard navigation and capture even when the grid moves.

## Execution

Retinue owns the layout tree, invalidation and worker pool. Its
[solver](../../crates/retinue-ui/src/scene/layout/solver.rs) calls
[Taffy's low-level box algorithms](https://docs.rs/taffy/0.12.2/taffy/);
there is no second Taffy tree. A flex or grid calculation requests child
measurements synchronously. A Retinue [uniform grid](../../crates/retinue-ui/src/layout/grid.rs)
already knows its cell bounds and can instead submit independent placements
as [worker batches](../../crates/retinue-ui/src/scene/layout/solver/batch.rs)
when an executor is available. A [text leaf](../../crates/retinue-ui/src/view/text.rs)
measures its paragraph at the proposed width; painting uses its placed glyphs.

Measuring a child during both measurement and placement does not mean it was
laid out twice. The [solver census](../../tools/benchmarks/README.md#shared-ui-workloads)
distinguishes repeated proposals from actual cache misses, including on workers.

Layout and preparation can run off the platform thread. For queued window
and overlay draws, Blend2D borrows the admitted Retinue workers, including
the caller. It does not start another pool. The [executor](../../crates/retinue-render/src/work/pool.rs)
shares available workers between ready elastic tasks. A pass that still needs
an earlier image does not take workers away from its producer.

Queued layout starts on one worker. Only a batch of independent placements
that missed the layout cache can borrow idle workers. They return to the pool
when that batch finishes, even if the solver still has serial work. The platform
owner continues handling input and publishes completed work. Do not add worker
time, owner occupancy and completion waits as if they were serial frame phases.

On the queued desktop path, pending layout yields to the event loop. After a
buffer is leased and repair is planned, [the render job](../../crates/retinue-ui/src/presentation_buffers/render.rs)
owns the target while required image producers and the destination pass run.
A wake lets the host poll completion. A stale lease cannot publish a window
update. The [overlay surface host](../../crates/retinue-ui/src/surface.rs)
and desktop both compare candidate ink with displayed ink before requesting a
writable mapping. If pixels need to change and all slots are busy, input stays
on the displayed frame. Identical ink can publish changed controls without a
writable slot. A page-only timing does not include host backpressure.

Input, timers and model updates request a scene comparison, not a repaint.
Only changed ink or actual surface exposure invalidates pixels. When the new
ink matches what is already displayed, input changes can
take effect without drawing or advancing buffer history.

The [shared mapped-frame owner](../../crates/retinue-ui/src/presentation_buffers/mapped.rs)
tracks the last frame actually committed to each Wayland buffer. When the
writable buffer is stale and a distinct existing mapping holds the accepted
frame, unchanged pixels can be copied from it. Stationary reads exclude pixels
that will be repainted; if that difference is too fragmented, the target is
repaired directly. The graph selects draw dependencies for the remaining repair
before the worker maps the bytes. It does not allocate a second buffer to make
a copy possible. The [translation planner](../../crates/retinue-frame/src/sections/viewport.rs)
can recognize either a scrolling viewport or a local drawing that moved intact,
such as a panel backdrop. Neither is sufficient on its own: a copy is valid
where the backdrop and paint order agree after translation. A stationary popup,
a replaced image, or a reordered card can require repainting both where the
old pixels would land and where the new content belongs.
X11 uses compositor-reported buffer age
against the same accepted-frame history. An unknown age requires full backing
repair; it does not imply that the entire window changed for presentation.

Settings resolves one [page projection](../../apps/wfgui/src/presentation/settings/frame.rs) for layout, ink and controls on both Wayland and X11. Button bounds become current only after the window accepts the matching frame; a late completion cannot restore controls from a previous visit. Text draws directly until optional coverage is ready.
Foundry publishes [pointer targets](../../apps/wfgui/src/presentation/foundry/publication.rs)
with the accepted scroll position. An outstanding layout cannot move a clickable
card. If an inventory refresh replaces the item or part at that index, the
old action is rejected. The [router](../../crates/retinue-ui/src/input/router.rs)
shares prepared hit regions and binding indexes with the accepted frame.
Pointer capture and presses stay on the live router.

[Image demand](../../apps/wfgui/src/app/resources.rs) follows the visible and
prefetched rows, not every pointer move. A scale change, new descriptor, retry,
cache clear or change to the other pane can require a new request list. Image
updates only re-record retained cards whose displayed resources changed.

The [desktop projection](../../crates/retinue-ui/src/lowering/programs.rs) binds
chrome, active page, right rail and their slots in authored paint order. An
unchanged parent can mount a changed child without recording its own ink
again. Ordinary mounts paint directly into the window. A translucent group
declares an image read, including when it contains another translucent group.
The [frame runtime](../../crates/retinue-frame/src/sections/issue.rs) resolves
only the image dependencies needed for repair. The target restores its own
opaque background; mounted children do not clear it. Optional image reuse is
a runtime decision, independent of the need for group opacity.
The [window test](../../apps/wfgui/tests/settings_window.rs) exercises dialog
input and navigation without a renderer switch.

Use the [workload matrix](../../tools/benchmarks/README.md#shared-ui-workloads) to compare
representative frames, and [profiling](profiling.md) to attribute a measured cost.
The [performance history](https://zeewanderer.github.io/retinue/research/benchmarks/)
keeps workload and machine configurations separate.
