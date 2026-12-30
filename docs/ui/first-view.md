# Build a view

[api:Text]: retinue::ui::Text
[api:Button]: retinue::ui::Button

A view is a C++ value with a body. In a view source, import `retinue.ui`,
bring the UI namespace into scope and compose a hierarchy. Here the parent
owns a counter. The button captures a handle to that same counter.

```cpp
struct Counter : View
{
    Observable<int> count;

    auto body() const
    {
        VStack({.spacing = 8})
        {
            Text(std::to_string(count()));
            Button("Add", [value = count] { value.set(value() + 1); });
        }
        .padding(8);
    }
};
```

In a view source, `auto body() const` is a result builder. Write the views
directly, without `return`. One expression keeps its concrete type. Multiple
expressions form siblings, not an implicit stack. A top-level `return`
opts out when a body needs ordinary C++ control flow.

`VStack` places `Text` above `Button`. The spacing separates the two children.
The final padding surrounds the whole group. Reading `count()` subscribes this
body to the count. A click sets the source instead of asking the window to repaint.

## Local values

A block can declare a value where later children need it. Declarations
don't occupy a layout slot or add spacing. In this example the button
always follows the count, and the message appears only at the limit.

```cpp
VStack({.spacing = 8})
{
    Text(std::to_string(count()));
    bool full = count() >= 10;
    Button("Add", [value = count] { value.set(value() + 1); }).disabled(full);
    if (full) { Text("Limit reached"); }
};
```

## Building a row

Name the row before `in`. The following views describe one row, and the
compiler infers the result. A named helper can use the same child syntax
by declaring `[[retinue::ViewBuilder]]` before its `auto` function.

```cpp
ForEach(items, \.slug)
{
    item in
    Text(item.name);
    if (item.owned) { Text("Owned"); }
};
```

The `in` clause passes a builder as the last argument of the call. Without
it, a trailing block supplies children to the container. Ordinary callbacks
and data helpers keep normal C++ return rules.

`ForEach` builds immediately, so its block can borrow locals. Actions and
[deferred layouts](../developer/declarative-layout.md#building-content-in-the-remaining-space)
run later: capture the values they need explicitly. See
[collection identity](views.md#collections) for stable keys and indices.

## Compilation

Use a component partition with a `.view.cppm` suffix and register it alongside
the owner's other views. See the [desktop target](../../src/wfgui/CMakeLists.txt)
and [search field](../../src/wfgui/shell/search_p.view.cppm) for a complete example.
Use the standard C++ headers for the types you use, including `<string>` for
the conversion above.

The trailing block is a Retinue language extension, not standard C++.
`tools/viewc` lowers it before the CMake module scan. A Clang pass checks
semantic constraints such as unsafe reference captures. The build separates
the component's declaration and implementation to keep body-only changes local.
The [editor adapter](../../scripts/clangd-views) understands the same syntax.
See [block examples and tests](../../test/ui/blocks.view.cpp).

Compiled components get a memberwise comparison unless they declare their
own. If a member cannot be compared, the component rebinds on new inputs.
The comparison covers the value of a pointer, not the data behind it:
use [observable state](state.md) for mutable data the body reads.
Copying a closure into another local doesn't extend the lifetime of its
references. Keep references to the temporary view out of retained callbacks.

Next: [identity and conditionals](views.md), [state](state.md) and
[layout](../developer/declarative-layout.md).
