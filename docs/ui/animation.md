# Animation And Clocks

[api:Canvas]: fn@retinue_ui::authoring::Canvas
[api:Animatable]: trait@retinue_ui::transition::Animatable

Model state changes immediately; presentation values interpolate toward it.
Choose the smallest tool that describes the motion:

| Tool | Use It For |
| --- | --- |
| `ViewContext::animated_with` | Retarget a named value with a specific curve |
| `InstanceGraph::with_structural_view` | Fade replacement ink and move surviving views to their new positions |
| `ViewExt::transition` | Explicitly reveal or translate a conditional branch or keyed row |
| `ViewContext::disclosure` | Interpolate the geometry of a section that stays mounted |
| `with_animation` / `with_transaction` | Animation intent on mutations outside views |
| `ViewExt::transaction` | Modify that intent within a subtree, including independently updated rows |
| `ViewContext::animated` | A custom interpolated presentation value |
| `Animatable` / `ViewContext::presented` | Interpolate selected fields of a custom layout or drawing value |
| `Canvas` with a sampled value | Custom drawing that follows an interpolated input |
| `motion::Playback` / `MotionProgram` / `Keyframes` | Explicit multi-stage or controlled motion |
| `ViewContext::time(schedule)` | A ticking timer or deadline-driven update |

## Keep Geometry And State Distinct

Interruption starts from the current presentation, not the old target. A
translation should change placement rather than rerecord its drawing. Input,
clipping and damage must follow the presented geometry. The
[tab example](../../crates/retinue-ui/examples/views/model/tab.rs) animates
width and color from the same selection change.

## Replace A Child

Use an ordinary conditional and name the two ink groups:

```rust
ui! {
    VStack(0.) {
        if expanded { header.named("header".into()) }
        else { search_button.named("search".into()) }
        following_row
    }
}
```

Mount the view with `InstanceGraph::with_structural_view(view, environment,
["header".into(), "search".into()])`. Change the state with `with_animation`.
The new tree is laid out immediately. Replacing a 44-point button with a
64-point header moves the following row by 20 points, not by 44 and then 64.
Both drawings can be visible in the same slot; only the live tree accepts
input. Each group fades as one image. Stable siblings retain their identity.
If a preceding sibling changes size, both alternatives follow the moving slot,
including when the change reverses mid-animation. No wrapper or extra layout
box is needed. A branch with multiple children still lays them out as siblings.
The same projection works after stack, grid or custom layout.

For an opaque edge insertion, mount with `InstanceGraph::with_presentation`
and `PresentationScope::with_effects([("header".into(), InkEffect::Move(Edge::Top))])`.
The header travels by its own height. Neighboring views follow exactly the same
placements as with a fade; the ink effect doesn't change their layout.

`Animation::spring(response)` preserves velocity when a structural
transition reverses. Use a non-spring curve for fixed-duration interpolation.
First mount, disabled animation and reduced motion do not introduce a fade.

## Reveal Along An Axis

Attach the effect to the child being inserted or removed, and supply timing at
the state change, for example `with_animation(timing, || expanded.set(false))`:

```rust
ui! {
    VStack(0.0) {
        Text("Details")
        if expanded {
            VStack(4.0) { Text("First") Text("Second") }
                .transition(Transition::VERTICAL)
        }
    }
}
```

Vertical and horizontal transitions keep content at its natural size and clip
only the moving edge's axis. Siblings use the animated extent, so they move
with it. Add `.offset(x, y)` to translate at the same time, or start from
`Transition::IDENTITY` for translation without shrinking. The effect follows
the mutation's animation; a plain mutation is immediate. For a local timing
override, use `Transition::VERTICAL.animation(timing)`. Unmarked children
still enter or leave immediately. A disabled animation transaction or reduced
motion takes precedence over either timing source.

Put `.transaction(|t| t.animation = None)` on the enclosing stack or collection
to suppress inherited timing for just that subtree. Nested rules run from the
outermost scope inward and do not change the state mutation or sibling views.
Use `t.disables_animations = true` to suppress explicit timing as well.

In a keyed collection, only keys entering or leaving animate; reordering alone
does not start an insertion. Reversing a transition resumes at its current value.

Only published drawing survives removal, not handlers, timers or observations.
External host surfaces cannot be isolated in a fading group. Hosts that record
ink separately, such as [Evaluate](../../apps/poe2companion/src/presentation/evaluate/evaluate_view.rs),
use `PresentationScope` on the accepted layout and
`PixelLayers::presented_section` to record live ink or replay a departure.
The callback receives the presentation clip for hit testing.

A direct progress value from zero to one is a valid custom-drawing tool, not a
performance bug by itself. Resolve immutable draw commands for that sample and
let the renderer track changed paint. Use phases/keyframes when that makes staging
clearer than a large progress-dependent drawing function.

## Schedule Work Only While Needed

Read time through the view context or the host timeline. The owner registers its
next deadline; unmounting cancels it. Paused/finished motion must stop waking the
host. Use wall-clock schedules only for real clock boundaries; animations use
monotonic time.

Honor `ReduceMotion` and disabled-animation transactions. Do not run a permanent
polling loop to animate a view. The host coalesces wakeups and supplies redraw
deadlines; views do not choose a rendering thread count.

See [motion and frame scheduling](../developer/ui-motion.md) for host responsibilities.
