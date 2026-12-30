# Inherited environment

Use the environment for a dependency shared by a subtree, such as a theme or
the desktop controller. A key supplies the default. An override affects only
the value below that modifier.

```cpp
struct Tint
{
    static constexpr Color initial{0xffffffff};
};

struct Swatch : View
{
    [[retinue::Environment]] Tint ink;
    auto body() const
    {
        Rectangle{}.fill(ink);
    }
};

// Where the parent places that child:
Swatch{}.environment<Tint>({0xff0000ff});
```

The attribute names the key; the property has the type of its default value.
Outside a named view, read the same value with `inherited<Tint>()` during
evaluation.

A sibling outside the override still sees its parent's value. A nested
override is local too. Prefer ordinary parameters when the dependency is
specific to one child. Passing a model handle through the environment is
not itself a subscription to every field. Read the [observable](state.md)
only where it is displayed.

See [nested scopes](../../test/ui/identity.view.cpp) and the desktop's
[root environment](../../src/wfgui/views.cpp).

## Shared appearance

Give a group a common color and text treatment. The template image uses
its own alpha and inherits the same foreground as the label:

```cpp
HStack({.spacing = 6})
{
    Image(icon).scaledToFit()
        .renderingMode(Image::RenderingMode::templateImage)
        .frame({.width = 16, .height = 16});
    Text(title);
}
.foregroundStyle(ink)
.minimumScaleFactor(.85)
.truncationMode(TruncationMode::tail);
```

An explicit template tint overrides the foreground. Leave photographs and
multicolor icons in their original mode. Text can override the parent's
scale, truncation, wrapping or alignment independently.

## Named fonts and inline color

Give a family in the host's font list a name with `Font::Role`. Calling
the role with a point size produces a font. Append a colored range to
keep the label and value in one paragraph:

```cpp
constexpr Font::Role smallCaps{1};
Text("Item Level: ").font(smallCaps(14))
    .foregroundStyle(muted)
    .appending(std::to_string(level), bright);
```

The example assumes the host provides a second family. A suffix without
an explicit color follows the base foreground. Color changes preserve
line breaks and shaped clusters. For a formatted value use
`Text::formatted("{:.1f}%", percentage)`. See the
[item properties](../../src/poe2companion/views/item_body_p.view.cppm).
