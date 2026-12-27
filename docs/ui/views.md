# Views and identity

A structural site identifies a child in its parent. A value changing at the
same site normally updates the existing child. Do not attach a new ID to
every revision of its data: that would also discard local state and motion.

## Conditional children

```cpp
return HStack({.spacing = 4})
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

## Collections

`ForEach(rows, makeRow)` uses each row's numeric `id`. For another stable
key use `ForEach(rows, &Row::key, makeRow)`. Keep keys unique among siblings.
In a list of saved builds, identity follows the build, not its index after sorting.
Use `ForEachIndex(count, makeSlot)` only when the slots themselves are stable,
as in the [reward panel](../../src/wfcompanion/views/rewards_p.view.cppm).

For a uniform grid with a large collection, use `LazyVGrid` to request the
visible range rather than expanding every element.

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
