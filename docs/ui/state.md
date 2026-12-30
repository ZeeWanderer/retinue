# State and bindings

[api:Binding]: retinue::ui::Binding

Read an `Observable` in the body that actually needs its value. Passing a
handle down the tree does not require a parent to read the value. A write
marks the subscribed body and the path needed to reach it. The next evaluation
can establish a different set of dependencies.

## Mounted properties

In a view source file, declare a local draft on the view. Read its value by
name. Pass its projected handle with `$` when a control needs to write it.

```cpp
struct Rename : View
{
    [[retinue::State]] std::string name{"Untitled"};
    [[retinue::FocusState]] bool editing;
    auto body() const
    {
        VStack()
        {
            TextField($name).focused($editing);
            Button("Clear", [value = $name] { value.set(""); }).disabled(name.empty());
        };
    }
};
```

The initializer runs on first use for each mounted identity. Reordering
keyed rows moves their drafts with them. Removing a row retires its draft.
`[[retinue::GestureState]]` supplies a gesture-owned handle in the same way.
Use `[[retinue::Observable]]` on a longer-lived model, not on the view.

## Bindings

A `Binding` gives a child read and write access to an existing source. For a
string observable named `query`, use:

```cpp
TextField(query.binding(), {.size = 14})
```

Project the property that the child needs. Reading an entire profile inside
the body subscribes it to the entire profile. Reading a projection subscribes
it to the final member. Both paths below follow the latest profile:

```cpp
auto title = profile.project(\.details.title);
auto enabled = profile.binding(\.details.enabled);
```

Use `Text(title())` to display the read-only value. Use `Toggle("Enabled", enabled)`
for a direct edit. An edit changes only that member; it does not restore the
rest of the profile from an older copy. You can also project from a binding
received from a parent.

Declare `[[retinue::Binding]] std::string title;` on a child and supply it
with `Child{.$title = model.$title}` when the model declares an observable
title. A local projected handle can narrow a binding without reading the
whole object:

```cpp
auto $options = planner.options.binding();
Toggle("Allow Omni", $options.omni);
if ($options.omni())
{
    Toggle("Prefer Omni", $options.prefer);
}
```

In a view source file, `\.details.title` is a `KeyPath` relative to the
value it reads. The compiler checks each stored member. A path stores
neither a copy of the profile nor a pointer to one particular instance.
Use it again on a different profile, or compose paths:

```cpp
constexpr auto details = \.details;
constexpr auto titlePath = details.appending(\.title);
auto otherTitle = otherProfile.project(titlePath);
```

In ordinary C++, the same path is `KeyPath<&Profile::details, &Details::title>{}`.
For computed [collection keys](views.md#collections), use a callable instead.

For a setting that can be rejected, give the toggle a read-only projection
and a request action. It then reflects the owner's decision. Compare
[Forma options](../../src/wfgui/builds/build_options_p.view.cppm) with
[overlay preferences](../../src/poe2companion/views/preferences_p.view.cppm).
The [binding hook](../../src/ui/observation.cppm) `onChange` runs for changed
writes through that handle, not for independent writes to its owner.

## Mutually exclusive choices

Use a picker inside a stack or flow. Each label supplies a value of the
selection type. The surrounding layout decides how to arrange the options.

```cpp
HStack({.spacing = 6})
{
    Picker(scenario.binding())
    {
        Text("Inactive").tag(1u);
        Text("Lower").tag(2u);
        Text("Upper").tag(3u);
    }
    .pickerStyle(Pill{94});
};
```

The [comparison control](../../src/wfgui/builds/build_statistics_p.view.cppm)
writes a local value. The [planner tabs](../../src/wfgui/builds/planner_p.view.cppm)
use `Picker(tab.project(), request)` instead: a rejected request leaves the
previous tab selected. The style receives the label, selected flag and
button state. A tag doesn't replace the [collection key](views.md#collections).

Apply `.buttonStyle(...)`, `.toggleStyle(...)` or `.pickerStyle(...)` to
a container to give its text-labelled controls a common appearance. A
control's own style wins. Style custom label compositions directly.

## Numeric fields

`TextField(quantity.binding())` also accepts integer and floating-point
bindings. A complete, finite number updates the model immediately. An
unfinished edit such as a lone minus sign stays in the field. A replacement
from the model takes precedence over the local draft.

On focus loss or Enter, the field formats the model value again. Invalid
input suppresses the submit callback. Keep a string binding when an empty
value has a separate meaning, such as an unbounded price filter.
See the [numeric editing tests](../../test/ui/edit.cpp).

## Empty Fields

Attach a prompt directly to a single-line editor:
`TextField(value).prompt(Text("Min").font(12))`. The hint does not count
toward the measured text width. Marked input hides the hint while you
compose; cancelling an empty edit restores it without committing a value.

## Disabled Controls

Use `.disabled(saving)` on a control or a group of controls. Descendants
can disable themselves but cannot override a disabled parent. Button styles
receive `state.isEnabled`; a custom body can read `isEnabled()`.

A disabled control loses keyboard focus and blocks clicks on its footprint.
Use `.allowsHitTesting(false)` instead for decoration that should let input
through. See [Storage settings](../../src/wfgui/shell/storage_p.view.cppm).

## Lifetime

Keep state that belongs to a mounted instance in its state storage. Keep data
used by several pages in a longer-lived model and pass it through the
[environment](environment.md). Capture handles by value for actions that
outlive the body. A reference to a stack local becomes invalid after the
body returns.

The event owner runs actions. A worker can read a published immutable input
but cannot take an editable control or its callback to a different thread.
See [input](input.md) for the distinction between display text and committed text.
