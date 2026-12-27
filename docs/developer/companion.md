# Companion lifecycle

A companion observes one game's lifecycle and owns presentation for that game.
The [service](daemon.md) owns canonical data. Keep the game process, observer,
service connection, overlay surface and logical windows distinct: none of
those lifetimes is a reliable substitute for another.

## Launch and replacement

The [launcher](../../src/session/launch.cpp) starts the requested command
and preserves its arguments. The [game owner](../../src/session/game.cpp)
tracks process lifetime. If an overlay is unavailable, that is not a reason
to terminate the game.

A rebuild stages a replacement at the same launch path. The companion can
defer replacement while a user is editing or interacting with a panel.
Passive indicators such as the XP line are not a reason to delay it. Check
that replacement completed before attributing a live observation to a build.
A successful compile does not demonstrate that the running instance changed.

In Path of Exile 2, open panels and unresolved trade offers delay replacement.
Live searches can resume without keeping a panel open. The replacement
[checks the game and character](../../src/poe2companion/handoff.cpp) before
resubscribing or continuing the [log reader](../../src/poe2companion/journal.cpp).
The handoff carries a read position, not chat text. A fresh launch skips
previous whispers.

## Observations and controls

A game producer publishes its own observations and health. A control request
returns through the owning companion. The originating request, not the
currently focused window, decides where a result belongs. On disconnect,
retire session-only observations. Do not discard [saved player data](player-data.md).

Compare the [Warframe user journey](../companion.md) with
[Path of Exile 2 windows](companion-presentation.md). Their domain policies
differ, but [focus, rendering and buffers](overlay-rendering.md) use the same
host mechanisms.
