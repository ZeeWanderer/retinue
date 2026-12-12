# Input And Focus

Attach interactions to retained content. The shared router uses the resolved
view geometry, clipping and painter order; do not construct a second page-wide
hit-test tree from manually rounded rectangles.

A host that already routes its own actions can use
`InstanceGraph::with_host_routed_input`. It still gets published geometry and
clipping, but the graph does not install view handlers or build its own target
index. The host is then the sole owner of dispatch, capture, and focus.

## Route A Gesture

`InputOptions` describes input behavior; `EventHandler` handles events with an
`EventContext`. Its local position is in the receiving target's coordinates.
Handling an event and stopping propagation are separate actions.

Capture a pointer for a drag, then release it on completion or cancellation.
Capture belongs to a stable target identity, not whichever item happens to be
under the next event. Hiding/removing the target or changing pages must cancel
ownership. Opening a blocking modal cannot silently strand a background press.

## Scrolling

Keep one `Scroll` per viewport. On desktop, pass the wheel event, scaled pixels
per notch and input timestamp to `desktop::scroll_input`. Route the returned
`ScrollInput` to the viewport under the pointer.

Wheel turns extend the destination without restarting from rest. Sample
`Scroll::offset` at redraw and include `Scroll::deadline` in the host clock.
Touchpad pixels apply directly. Use `ScrollInput::step` for keyboard paging
and `Scroll::to` without animation for a dragged thumb.

Wayland hosts use fractional wheel steps when available, otherwise discrete
steps. Do not add the pixel axis to a wheel step from the same event.

## Keyboard Focus

Keyboard navigation establishes visible focus. A mouse press must not leave a
keyboard-focus outline on every clicked control. Keep traversal inside the
active modal. Resolve hit tests and visible focus rings against the same
displayed geometry.

In the desktop shell, F6 moves between window controls, the current page and
the visible activity rail. Each area owns its local selection. Route keys and
text composition to the same area. An unhandled key must not reach a field
in another area. Pointer capture is independent of keyboard focus.

Text editing uses the shared line editor and host clipboard/IME integration.
A custom text field is more than drawing a string: it needs caret, selection,
keyboard commands and focus ownership.

## Popups And Overlay Policy

Put popup content above the owning page, outside a scrolled content subtree.
Handle outside presses, Escape and dismissal through one owner. Native game focus,
global shortcuts and click-through policy remain in the companion host, not in
generic view events. See [hosts](hosts.md).

Test captured drags beyond bounds, removal while pressed, page switches, modal
opening, scale changes and release after focus loss. Geometry tests alone do not
prove a live compositor or game interaction works.
