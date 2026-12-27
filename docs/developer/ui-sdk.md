# Interface

Retinue's C++ UI module lets a desktop page and an overlay panel use the same
controls, layout rules and input behavior. A view describes what belongs on
screen for its current inputs. It doesn't draw into a host buffer, schedule a
refresh loop or manage a raster cache.

## Build a feature

1. [Compose a view](../ui/first-view.md) with text, buttons and layout containers.
2. [Choose identity](../ui/views.md), [observable state](../ui/state.md) and [inherited dependencies](../ui/environment.md).
3. Define [layout](declarative-layout.md), [drawing](ui-drawing.md) and [animation](../ui/animation.md).
4. Check [input](../ui/input.md) in the [host window](../ui/hosts.md).

## Follow an update

`retinue.ui` supplies the authoring expressions. The mounted tree tracks
the state read by each body. Layout consumes a snapshot, producing local
geometry, draw operations and interaction targets. The host accepts compatible
results together. See [invalidation](ui-invalidation.md) for what to recompute
and [the CPU pipeline](render-pipeline.md) for what to paint.

## Choose a composition

- Arrange a small group with `HStack`, `VStack` or `ZStack`. Use `ForEach`
  for keyed siblings and `LazyVGrid` for a large scrolling collection.
- Keep individually interactive controls in the hierarchy. For a single
  measured illustration, [draw with a canvas](ui-drawing.md#draw-a-measured-illustration).
- Give independently movable panels their own positions in a `WindowStack`.
  Use a `Popover` for a temporary attachment or `HoverPreview` for a preview
  that follows its source.
