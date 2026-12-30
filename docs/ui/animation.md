# Animation and clocks

[api:withAnimation]: retinue::ui::withAnimation

Use a value-scoped animation when one input drives a change. For example,
the [desktop search field](../../src/wfgui/shell/search_p.view.cppm) attaches
timing to expansion:

```cpp
.animation({std::chrono::milliseconds(200), Curve::ease_in_out}, expanded)
```

`withAnimation` instead applies timing to mutations inside an action.
Ordinary geometry and opacity can interpolate after placement. A departing
child retains its last visible ink while the transition runs, not a live
input target.

Set the transition on the conditional group or keyed collection that
owns the change. For example, slide in from the right with a fade, then
slide out to the left without fading:

```cpp
.transition({.insertion = {.offset = {12, 0}},
             .removal = {.offset = {-12, 0}, .fade = false}})
```

Omit `removal` to use the same effect in both directions. Reversing a
removal starts from the displayed position and opacity. The new child
gets its own input lifetime, even if it has the same ID.

## Scope a transaction

Use `.transaction` to change timing for a subtree, including changes made
with `withAnimation`. This keeps a live reading stationary while its parent
animates:

```cpp
Reading{.value = value}.transaction([](ViewTransaction& tx) {
    tx.animation.reset();
    tx.disablesAnimations = true;
});
```

Resetting the animation alone clears inherited timing. Set
`disablesAnimations` as well to prevent a nested value-driven
`.animation` from introducing a new one.

## When layout depends on the moving value

The [desktop workspace](../../src/wfgui/shell/workspace_p.view.cppm) derives
the grid width from the fraction of each rail currently visible:

```cpp
auto animatableData()
{
    return std::tie(left, right);
}
```

That value is sampled before evaluating dependent layout. Otherwise a grid
can choose the final column count at the beginning of a transition and
then slide its already rearranged content into place. Do not interpolate
the output a second time. Each field can have an independent start time.

## Clocks

Use `TimelineView` for text or content that changes with time. A countdown
shown in minutes needs a new value at the next minute boundary, not on
every display refresh. Set the next deadline in the supplied context.
Leave it unset when the value has stopped changing.

Use `TimelineView(AnimationSchedule{...}, ...)` for decorative motion, such
as the [price placeholder](../../src/poe2companion/views/skeleton_p.cppm).
With reduced motion enabled it renders at zero elapsed time and requests
no ticks. Functional deadlines such as a notice expiring still run.
Read `reducedMotion()` in a view when it needs its own static alternative.

[Motion tests](../../test/ui/motion.view.cpp) | [Invalidation](../developer/ui-invalidation.md)
