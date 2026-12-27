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
