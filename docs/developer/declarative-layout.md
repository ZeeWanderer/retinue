# Layout

Choose a container by the relationship between children, not by the current
pixel coordinates. Layout values are logical units. Apply scale once at the
boundary rather than multiplying every measurement in a view.

| Container | Placement |
| --- | --- |
| `HStack` | Horizontal siblings, vertical alignment |
| `VStack` | Vertical siblings, horizontal alignment |
| `ZStack` | Layered siblings with a shared alignment |
| `HFlow`, `VFlow` | Wrap into new lines when the current line fills |
| `ScrollView` | Moving content in a clipped viewport |
| [`Grid` and `GridRow`](../ui/views.md#align-rows-and-columns) | Shared column widths across a table |
| `LazyVGrid` | Visible range of a uniform collection |
| [`ViewThatFits`](../ui/views.md#adapt-to-available-space) | First suitable alternative for the available space |
| `FittingLayout` | Content whose construction needs the measured size of other children |

## Measurement and placement

A parent proposes space. A child measures its content under that proposal.
A frame can fix one dimension and leave the other intrinsic. Alignment
positions the measured child inside the frame. A frame is not automatically
a clip.

```cpp
Text(title)
    .padding(6)
    .background(tile, {.cornerRadius = 8})
    .frame({.width = 180, .alignment = Alignment::topLeading})
```

Here the background covers the padded label, not the full frame. Move it
after the frame to cover the entire slot. Backgrounds, overlays and masks
receive the primary view's measured size.

For text in a row, choose `VerticalAlignment::firstTextBaseline` or
`VerticalAlignment::lastTextBaseline` to align glyphs instead of boxes.
The row asks its children for those guides. A centered row does not need
to collect them. If a parent starts asking for baselines after measuring
a child, the child can derive them from its existing boxes and shaped text.

## What changes between frames

```cpp
HStack()
{
    Rectangle{}.fill({0xff303030}).width(4);
    Circle{}.fill(selected ? accent : muted).width(12);
}
```

The [UI program](../../src/ui/program.cppm) shares the stack structure and
instruction order across instances. The first fill is constant. The second
is an input even if the selection has stayed the same for many frames.
Changing only that color leaves measurement and hit testing alone. Changing
a width can affect sibling placement. Adding or removing a child also changes
which identities participate in layout and transitions.

Use ordinary view expressions. The compiler can share scale-independent
literal fills; anything it cannot prove constant stays bound at runtime.
Layout scale, inherited styles, fonts and available space are still inputs.
See [updating a recorded view](render-relocate.md#updating-a-recorded-view)
for how a change reaches the renderer.

## Building content in the remaining space

Use a regular stack when all the children can be built independently.
A lazy grid needs to know its viewport before it can build even the first
row. Measure the header instead of guessing how tall its controls will be:

```cpp
FittingLayout(RemainingColumn{.size = area, .spacing = 8})
{
    Header{};
}
.content()
{
    [rows, scroll] size in
    GridLayout grid{.viewport = size, .minimum_cell = {150, 48}};
    LazyVGrid(grid, scroll, rows)
    {
        item in
        ItemView{.item = item};
    };
};
```

The builder receives points, not pixels. Capture by value because the
builder can run again when a sibling changes. For intrinsic text, provide
the same font table with `.environment<FontFamilies>(fonts)` at the root
that you pass to the host. The [collection pages](../../src/wfgui/collection/page_p.view.cppm)
share this arrangement. Their [toolbar](../../src/wfgui/collection/toolbar_p.view.cppm)
uses `AdaptiveRow` to measure both ends before allocating the middle field.
When the minimum width will not fit, the field and trailing controls wrap
together without replacing the editor.

The grid above uses each item's `id`. Pass an explicit
[key path](../ui/views.md#collections) before the builder to choose a
different stable, unique key. Keep the collection immutable;
publish a new collection for inserts, edits or reordering. Scrolling an
unchanged grid can reuse overlapping cells without calling their builders.
Do not rely on a builder running to refresh a label or perform a side effect.

When a value affects just one cell, read it in that cell's view body. For
example, pass an observable price to `ItemView` and read it there. Reading
the price in the grid builder instead makes the entire mounted interval
depend on it.

A layout policy can supply a compile-time `measurementOrder` when one slot
needs another's measured size. List each prerequisite once. The policy's
`proposal(slot, sizes)` sees the sizes measured so far; this does not
reorder the controls. [Evaluate](../../src/poe2companion/views/evaluate_p.view.cppm)
measures the title and actions before offering space to the item, then
mounts the results grid with the height left over.

## Scrolling

The three-child scroll form measures fixed controls first and allocates
the remaining height to the middle child. Header and footer stay outside
the moving clip. Give an item an explicit image slot when the asset may
arrive later. Keep the scrollbar's occupied width out of the content's
proposal. Content insets and fixed controls serve different purposes.

Use `ScrollFit::proposal` to fit a short list to its contents while capping
a long list at the proposed height. Use `ScrollFit::overflow` for a section
that should receive wheel events only when its content exceeds that height.
Both respect the explicit limit.

Use `onScrollGeometryChange` on a `Scroll` to observe a presented viewport.
For example, pass this position to a grid to fetch prices only when its
visible items change:

```cpp
auto position = scroll.onScrollGeometryChange(&ScrollGeometry::visibleItems,
    [prices](std::optional<GridRange> rows)
    {
        if (rows) prices->request(rows->first, rows->end);
    });
```

The range includes partially visible cells after ancestor clipping and
excludes the end index. Each subscription receives its first value, then
only distinct values. A projection can also be a function, for example
one that tests whether the viewport is near the end. A two-argument handler
receives the optional previous value and the new value. Chain a separate
one-argument `onScrollGeometryChange(handler)` for precise scroll geometry
when preserving the position within a row.

[Measurement](../../src/ui/measure.cpp) | [Placement](../../src/ui/layout.cpp) | [Scroll state](../../src/ui/scroll.cppm) |
[Animation under a changing proposal](../ui/animation.md)
