# Views and identity

A structural site identifies a child in its parent. A value changing at the
same site normally updates the existing child. Do not attach a new ID to
every revision of its data: that would also discard local state and motion.

## Conditional children

```cpp
HStack({.spacing = 4})
{
    Text(title);
    if (hasWarning)
    {
        Text("Check build");
    }
    Button("Open", open);
};
```

Only the chosen branch reads state and produces children. An absent child
does not reserve a gap. The trailing button keeps its identity whether or
not the warning is present. A group contributes siblings rather than a new
layout container.

To wrap a view only in one branch, apply `.when` inline:

```cpp
Image(picture)
    .when(round, [](auto image) { return image.clipShape(Circle{}); })
    .frame({.width = 32, .height = 32});
```

Like an `if`, this switches between two structural sites. To vary a
property without replacing a stateful child, change the modifier's value
instead, for example `.opacity(selected ? 1. : .6)`.

## Select among cases

Use a `switch` inside a builder when the alternatives share a selector.
Each case has a braced body and ends without `break`. Multiple labels may
share a body. Only the selected body runs, and each body has its own
identity. See the [listing row](../../src/poe2companion/views/listing_row_p.view.cppm).

## Share available space

Apply `.flexible()` as the outermost modifier on a direct stack child.
The stack reserves spacing, fixed siblings and minima before distributing
the remaining width or height. Higher priorities go first. Peers split
the available space, returning any share above their maximum.

```cpp
HStack({.spacing = 8})
{
    Text(title).truncationMode(TruncationMode::tail)
        .flexible({.minimum = 48, .layoutPriority = 1, .alignment = Alignment::leading});
    Text(shortcut);
}
.width(240);
```

Without a finite proposal the stack measures intrinsic sizes. A flexible
slot does not clip its content. For a dependent viewport built from
measured siblings use `FittingLayout` instead.

## Align rows and columns

For a small table, use `Grid`. Each column takes the width of its widest
cell across all rows. With a finite width, `flexibleColumn` receives the
space left after the other columns and spacing. Make long names multiline
to let them wrap in that space.

```cpp
Grid({.horizontalSpacing = 12, .verticalSpacing = 6,
      .alignment = VerticalAlignment::firstTextBaseline,
      .columns = {HorizontalAlignment::leading, HorizontalAlignment::trailing},
      .flexibleColumn = 0})
{
    ForEach(metrics, \.name)
    {
        metric in
        GridRow()
        {
            Text(metric.name).multiline();
            Text::formatted("{:.2f}", metric.value);
        };
    };
}
.width(320);
```

An `HStack` can use the same `firstTextBaseline` alignment or
`lastTextBaseline` for the last line. A view without text uses its bottom
edge. For example, give an icon a baseline 14 points below its top with
`.alignmentGuide(VerticalAlignment::firstTextBaseline, 14)`.

See the [build statistics tables](../../src/wfgui/builds/build_statistics_p.view.cppm).
For a large scrolling collection with uniform cells, use `LazyVGrid`:
it does not need to measure every row to find shared widths.

## Adapt to available space

`ViewThatFits` considers alternatives in declaration order. It tests
intrinsic size on the specified axes, then uses the last option with the
original proposal if none fit.

```cpp
ViewThatFits(Axis::horizontal)
{
    Text("Inputs changed. Results below use the previous values.");
    Text("Inputs changed. Showing previous results.").multiline();
}
.width(available);
```

Only the chosen alternative paints or receives input. Alternatives can
still be built and measured, so use a conditional instead if the other
branch must not exist.

## Collections

An `Identifiable` row provides an `id` field or a const `id()` accessor.
`ForEach(rows, makeRow)` uses that value automatically. Choose an integer,
enumeration or string that stays unique among siblings. A duplicate key
rejects the update. Renaming a build should change its label, not its ID.

Use a `KeyPath` to choose a different member. Here the build keeps its
state after sorting, even though its displayed rank changes:

```cpp
ForEach(rows, \.build.slug)
{
    row, index in
    Text(std::to_string(index + 1));
    Text(row.title);
    if (row.pending) { Text("Pending"); }
};
```

Write `row in` if you only need the row. The name is local to the block;
changing it to `index` does not select the position. For an explicit C++
type, use `(Row const& row) in`. For unique values that
are their own IDs, use `ForEach(names, \.self, makeLabel)`. Plain C++ member
pointers and callables also work. See [folder selection](../../src/poe2companion/views/folder_picker_p.view.cppm).

Use `ForEach(count, makeSlot)` for fixed positions, as in the
[reward panel](../../src/wfcompanion/views/rewards_p.view.cppm).
When a collection represents fixed slots rather than distinct items, use
`ForEach(values, byPosition, makeSlot)`. Replacing a value keeps that slot’s
state. For a large uniform grid, `LazyVGrid` uses
the same ID rules as `ForEach` and requests only the visible range.

For content between fixed bars, set `.indicator = {.topShadow = {0x30000006},
.bottomShadow = {0x30000006}}` on a scroll view or grid. Each shadow appears
only while more content lies beyond that edge. It stays inside the viewport
and stops before the scrollbar. See [relic suggestions](../../src/wfcompanion/views/suggestions_p.view.cppm).

## Intentional replacement

Use `.id(...)` when the same structural position represents a new object.
The [desktop workspace](../../src/wfgui/shell/workspace_p.view.cppm)
uses a page ID for the collection slot. Changing a filter within a page is
not changing pages. See [identity tests](../../test/ui/identity.view.cpp)
and [transition lifetimes](animation.md).
