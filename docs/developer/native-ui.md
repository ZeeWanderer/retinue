# Desktop app internals

`wfgui` uses the same view and frame pipeline as the overlays, with desktop
window ownership. The [application](../../src/wfgui/main.cpp) supplies the
host, resources and service session. The [root view](../../src/wfgui/shell/root_p.view.cppm)
composes the workspace and its transient controls.

## Layout and interaction

Page selection controls center content. Opening a side rail changes its
available width, not the identity of all its cards. Sample the rail fractions
before choosing the grid's columns. Check both directions and a reversal
while a long search query is visible. See [animation](../ui/animation.md).

Keep menus above the content they refer to. Dismissing an alert choice with
Escape must not write a new setting. The Activity bell represents Off,
GUI and On; those are distinct subscriptions, not a two-state checkbox.

## Preview a change

```bash
./wfgui --preview compact.png --page foundry --scale 120 --collapse left
./wfgui --preview inventory.png --page inventory:mods --scale 100
./wfgui --preview card.png --page builds:card
```

Run `wfgui --help` for the current page and interaction selectors. Keep
sample-data tests separate from `--live` previews. Confirm keyboard focus,
scrolling, pending data and interaction in a real window as well.

[Source organization](gui-organization.md) | [Desktop usage](../gui.md)
