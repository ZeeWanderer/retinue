# Window and overlay hosts

[api:Window]: retinue::ui::Window

Use `WindowGroup` to establish the screen bounds for a set of logical panels.
A `Window` receives its own position and placement policy. Position, z-order,
keyboard focus and model lifetime are different properties. Bringing a
panel forward must not redirect an in-flight request.

## Independent panels

Give each independently draggable panel its own position. Keep the item under
inspection alive when opening Settings. Use a modal only when the earlier
action really must wait, such as confirmation of a destructive change.
A popover uses an accepted anchor rectangle and available screen space.

## Presentation

The desktop owns a top-level window. The overlays instead follow game
visibility and expose only the appropriate interaction regions. A temporary
loss of game focus is not the same as closing a logical panel.

The host acquires a usable backing, submits the update and waits for a
completion event. Only eligible completed work can update hit targets and
[damage history](../developer/render-relocate.md). See
[overlay presentation](../developer/overlay-rendering.md).
