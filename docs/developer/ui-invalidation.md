# Invalidation

A state change, a changed layout proposal and damaged pixels have different
owners. Use the earliest fact that actually changed.

| Change | Work to reconsider |
| --- | --- |
| Edited text | Display run and caret positions; measurement if the intrinsic extent participates |
| Same-sized icon becomes available | Picture and affected ink, not the grid's column count |
| Rail changes width | Descendant proposals, wrapping and visible grid range |
| An existing clipped collection scrolls | Placement, visible range, hover, exposed and changed ink |
| A different backing is acquired | Restoration, even if no body changed |

Observable reads locate the bodies to visit. In the compiled view program,
`retinue::ui::ir::Body` pairs structural instructions with current values.
An `ir::Instruction` describes the extent and reads of a subtree. An
`ir::Constraint` indexes the same program when layout needs a proposal,
without duplicating its values. An unchanged instance may
still move: don't confuse instance identity with a placement. A change
inside a fixed frame may need new ink without changing the parent's extent.

A [custom illustration](ui-drawing.md#draw-a-measured-illustration) produces
an `ir::Drawing`. Moving it changes the placement of an existing recording;
changing the text or artwork can replace the recording itself.

When a grid scrolls, match mounted cells by identity first. Newly visible
cells have no prior layout to reconcile. The [layout scheduler](../../src/ui/layout.cpp)
distributes those cells across workers, keeping each cell's dependencies
local. For example, a background still gets the measured size of its
content, without a separate scheduled job for each decoration.

On resize, cells with new layout proposals can use the same worker lanes.
Let layout supply the available space when a cell only needs to stretch.
For example, [Foundry](../../src/wfgui/collection/equipment_p.view.cppm)
keeps the item and its picture as inputs. Changing the width refits its
portrait and part slots without rebuilding the card body. Take the cell
size as a builder argument when it really changes which content to show.
Matching children keep their accepted measurements if their inputs still agree.
The [window](../../src/wayland/window.cpp) finishes the current draw and takes
the latest size when it can submit again. Only released slots can change size.
The first frame at the new extent repaints the whole backing; the old hit
regions stay active until that frame is accepted.

For a flexible row or grid, an ink-only change can reuse the space already
negotiated with its siblings. A different proposal, font collection, child
order or geometry input makes [layout](../../src/ui/measure.cpp) negotiate
again. This applies to fitting measurements as well as the displayed layout.

A button keeps its displayed action until the [surface](../../src/ui/surface.cppm)
accepts the new frame. This also applies when the label changes first and the
button captures a new value while that frame is pending. Rejecting the frame
keeps the old action. When the latest frame is already displayed, changing
only the callback takes effect immediately without a redraw. Removing or
disabling the button revokes it immediately.

See [layout](declarative-layout.md), [state](../ui/state.md) and
[buffer repair](render-relocate.md). For a suspected regression, record the
changed inputs, affected geometry and actual repair separately.
