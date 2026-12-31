# Overlay presentation

The display may have many logical panels on a single output. Moving one
panel or dismissing a popover must not remap every other window. The
[Wayland host](../../src/wayland) handles surfaces and buffers.
`src/session/pump.cppm` coordinates requests, completion and accepted input.

## Focus and visibility

When the game loses focus, suppress the game-facing scene. Temporarily hiding
a panel is different from dismissing it. Restore the same logical selection
on return if it is still valid. A passive panel must let game input through.
An interactive overlay should expose only the relevant hit regions.

[Game activation](../../src/session/activation.cpp) and global shortcuts
are separate from [control focus](../ui/input.md). A game managed through
XWayland can require game-window integration even when the rendering surface
is Wayland.

## Frame lifetime

A client owns at most the backing it acquired. The [CPU renderer](render-pipeline.md)
finishes its writes before submission. Repair the leased buffer and send the
current change region to the compositor. Do not treat frame credit and release
of a particular buffer as the same event. See [repair](render-relocate.md).

Both desktop and overlay windows wait for frame credit, a free buffer and
completion of the previous writer before sampling a new visual state. If
the compositor returns credit first, input and keyboard deadlines remain
active, but animation does not wake the loop. The next buffer release lets
the window sample the latest state without replaying intermediate changes.

Test a passive scene, an interactive scene, a drag, loss and return of focus,
and closure with a pending update. A transparent preview checks neither
compositor behavior nor the game's restored input.
