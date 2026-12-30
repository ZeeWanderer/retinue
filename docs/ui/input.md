# Input and focus

Input uses the geometry of the last accepted display. A pointer can move
while the next frame is still being computed. A hit test must not mix a
future clip with an old button position.

## Pointer and keyboard

A point lookup finds the frontmost control, enclosing hover observers and
a scroll viewport. A passive hover observer doesn't make a new clickable
region. Pointer capture belongs to the control that began a drag. Moving
the same control keeps capture; removing it cancels the interaction.

Use `.gesture(drag, {.isEnabled = !pinned})` when a drag is optional.
Pinning cancels the preview without committing a move. Buttons in the
drag region remain available. In contrast, [disabling the whole control](state.md#disabled-controls)
blocks its input.

To combine a tap and a drag on one target, apply `.gesture(drag)` directly
to a button or after `.onTapGesture(...)`. A release below the threshold
activates the tap. Once the pointer crosses the threshold the drag owns
that press, even if it moves back. Use `.contentShape(ContentShape::circle)`
on a round control to leave the corners available to the view behind it.

`.onAnchorChange(...)` observes the visible rectangle in logical points
after a frame is accepted. Its callback receives a changed rectangle or
an empty optional when a previously visible anchor becomes fully clipped.
The observer does not add a clickable region. See the
[input examples](../../test/ui/input.view.cpp).

For movable windows, attach `position.dragGesture(...)` to the title
using the window's [panel position](../../src/ui/composition.cppm).
The preview follows the pointer after two logical points of movement.
Cancellation restores the prior position. Persist a new position only
in the callback that runs on release.

A click on an exposed button should activate that button even if a different
field held keyboard focus. The [focus state](../../src/ui/observation.cppm)
and route map identify the new destination together. Tab and Shift+Tab
move among eligible controls, not hidden panels or passive observers.
Use `FocusState` and `.focused(...)` to couple focus to an action like search.
A focus request for a mounted button inside a scroll view can move the
viewport. The button doesn't receive keys until its new position is visible.

## Keyboard selection

In a suggestion list, the field keeps focus. The highlighted suggestion
can change without replacing the typed text or committing a choice.
[Choice movement](../../src/session/controls.cppm) skips unavailable rows.
Leave Home and End to the editor by passing `false` for `edges`.

Mark each row with `.scrollTarget(row.id)` inside a `ScrollView`. When
the highlight moves, call `position.scrollTo(row.id)` on its
[scroll position](../../src/ui/scroll.cppm). Use a key unique to that
viewport. The marker does not make a row clickable. The request uses the
mounted row's measured bounds, including nested scroll areas. A newer
request or manual scroll supersedes it. This works for mounted rows;
it doesn't materialize a missing cell in a virtual grid.

## Editing

`TextField` changes a binding when text is committed. A pending composition
can temporarily replace the displayed selection without publishing that
draft to a search query. Secure fields display bullets and do not offer
the original value for clipboard selection. Keep display positions aligned
with grapheme boundaries.

[Route implementation](../../src/ui/routes.cpp) | [Interaction tests](../../test/ui/input.view.cpp) |
[Editor tests](../../test/ui/edit.cpp)
