# Inherited environment

Use the environment for a dependency shared by a subtree, such as a theme or
the desktop controller. A key supplies the default. An override affects only
the value below that modifier.

```cpp
struct Tint
{
    static constexpr Color initial{0xffffffff};
};

// In a child body:
return Rectangle{}.fill(inherited<Tint>());

// Where the parent places that child:
Swatch{}.environment<Tint>({0xff0000ff});
```

A sibling outside the override still sees its parent's value. A nested
override is local too. Prefer ordinary parameters when the dependency is
specific to one child. Passing a model handle through the environment is
not itself a subscription to every field. Read the [observable](state.md)
only where it is displayed.

See [nested scopes](../../test/ui/identity.view.cpp) and the desktop's
[root environment](../../src/wfgui/views.cpp).
