# Relocation and repair

A compositor needs to know what changed relative to the last displayed
frame. The renderer needs to know what is missing from the particular buffer
it acquired. Those regions may differ.

Suppose the client alternates buffers A and B. The last displayed frame was
B. A has missed changes already present in B. Even if this frame changes
only one small label, updating just that label in A can restore stale pixels.
An unfamiliar backing needs a complete valid image before presentation.

## Moving content

When a row moves, its local draw commands can stay unchanged. The renderer
includes the old and new clipped ink bounds in the damage and replays the
intersecting scene in order. It does not copy pixels from one position in the
buffer to another. A fixed scroll shadow and a moving highlight, for example,
need not move with the same row.

[Output](../../src/paint/raster.cppm) keeps four accepted changes. A buffer
that missed more than four changes, or belongs to a different output epoch,
gets a full repair. A rejected presentation never advances that history.

The [scene comparison](../../src/paint/changes.cpp) and
[region operations](../../src/paint/damage.cppm) preserve spatial information
through planning. Report current damage separately from backing repair.
Check repeated scroll, direction reversal and a change within the viewport
against a fresh rendering of the same presentation.

## Updating a recorded view

At compile time, the [UI program](../../src/ui/program.cppm) projects the
view structure into ordered paint and input steps. A sizing modifier
can contribute a measured offset without becoming a draw command. A
border still paints after its content. Both steps read the measured boxes
for this instance, not a copy of the view hierarchy.

Suppose one update changes a background and the next changes a label. If
both updates arrive before presentation, applying only the label change to
the last displayed frame would lose the background. The
[layout worker](../../src/ui/layout.cpp) uses the recorded operand changes
only for the matching predecessor. Otherwise it compares the current values
with the accepted version.

A view that only adds a click target can share its child's drawing list
while keeping a separate input lifetime. A translation, clip or compositing
effect still needs its own placement. For simple color changes, the recorder
can reuse geometry and shaped text when each paint site has a corresponding
command. If the previous list omitted a transparent shape, it records the
list again. None of these choices requires a cached bitmap.

The recorder can also retain a later opaque rectangle as a restart point.
Only when the rectangle and its inherited clip cover the entire repair
can the renderer skip the commands before it. See
[resources and residency](render-residency.md) for how it handles groups.

## Updating inline text

A label and its value can share a shaped paragraph without always sharing
the same damage. For example, when a differently colored number changes
from 80 to 81, the glyphs in the caption can stay put. The renderer compares
the [same color batches](../../src/paint/text_batches_p.cppm) it submits to
Blend2D. It repairs the changed batch as a unit: cutting through the previous
digit can alter antialiasing at the clip edge. If the font, glyph positions
or batch boundaries change, it includes the old and new label bounds instead.
