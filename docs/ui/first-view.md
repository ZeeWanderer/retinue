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
        return VStack({.spacing = 8})
        {
            Text(std::to_string(count()));
            Button("Add", [value = count] { value.set(value() + 1); });
        }
        .padding(8);
    }
};
```

`VStack` places `Text` above `Button`. The spacing separates the two children.
The final padding surrounds the whole group. Reading `count()` subscribes this
body to the count. A click sets the source instead of asking the window to repaint.

## Local values

A block can declare a value where later children need it. Declarations
don't occupy a layout slot or add spacing. In this example the button
always follows the count, and the message appears only at the limit.

```cpp
return VStack({.spacing = 8})
{
    Text(std::to_string(count()));
    bool full = count() >= 10;
    Button("Add", [value = count] { value.set(value() + 1); }).disabled(full);
    if (full) { Text("Limit reached"); }
};
```

The same rule applies in a helper marked `[[retinue::ViewBuilder]]`.
Declarations are local to their block. Only the selected branch runs.
An action runs later, so capture the handle it needs by value rather than
borrowing a block local.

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

Next: [identity and conditionals](views.md), [state](state.md) and
[layout](../developer/declarative-layout.md).
