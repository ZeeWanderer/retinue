# Health reporting

Use `retinue warframe doctor` or `retinue poe2 doctor`. There is no separate
offline switch. Installed files, service availability, observations from the
current game and unresolved incidents answer different questions.

| Evidence | What it can establish |
| --- | --- |
| Installed files | The known compatibility checks for that installation passed or failed |
| Service | The socket is waiting, the worker replied, or activation failed |
| Session | A specific game instance replied or supplied a report |
| Feature check | The last exercised path succeeded or failed |
| Incident | A recorded failure has not yet been cleared by a successful observation |

An untested check hasn't run or is waiting for the game to be ready.
An unknown result lacks sufficient evidence.
An idle daemon does not make the installed game incompatible. An old incident
can still matter when a newer session has not exercised the affected path.
The incident time is the last recorded failure, in local time with the UTC
offset. It is not the time of the current check.

Warframe's **Weapon upgrade slots** check verifies the weapon class and the
calls used to count and select upgrades. It takes an actual weapon to check
its methods and read its upgrades. **Combat display** verifies that the
executable's HUD code agrees on the damage record layout. It does not mean
a live HUD was found, a hit was observed or a calculated damage value was
confirmed. Both file checks run without launching Warframe.

PoE2's **Local entities** check follows the game's Player lookup independently
of **Server data**. A server check can fail while the local lookup still
passes. **Gold** needs both, but **Social** only needs server data.

**UI display** checks how Warframe stores movie objects and text.
**UI control names** checks a separate field that identifies controls, such
as the item name on a reward card. The packaged movie checks verify that
the expected controls exist. None of these file checks proves that a live
screen is open or that its labels are ready to read.

Warframe can sit at the login screen without an active account or any game
menus. The companion still checks both. It expects an account profile once
inventory arrives, and expects the game UI after login, a panel opening or a
previous successful UI read. A missing profile or an empty movie registry
must persist for three seconds and be confirmed by another live read before
it counts as a failure. Invalid movie entries are not an empty registry.

Warframe can deliver the inventory before the player profile appears, or
remove the profile just before exit. During that gap the native inventory
check reports `waiting for inventory profile`. If the profile is still absent
on a live sample after three seconds, the check fails. Unreadable or invalid
data still fails immediately. Only a native sample matching the active
inventory can clear the incident, not a saved profile or a different update.

**Equipment instances** (`equipment_instances`) reports whether the companion
could read the equipment copies and configurations used by the planner and
`build-stats`. A successful `http_inventory` check means the response was
read, not that every configuration was valid. If a configuration is malformed,
the inventory remains queryable but the companion withholds the incomplete
equipment list. **Equipment pools** is a separate check for the game catalog.

## Reporting a failure

Keep a failed read distinct from an empty dataset. Name the specific operation
and report a concise reason. A fallback supplying useful output does not
turn the failed reader into a verified success. For example, a successful
price lookup does not verify the currently hovered item. Use the same check
identity on recovery so a successful rerun can resolve the incident.

Compare `retinue warframe status` with `retinue warframe incidents`.
See [terminal reporting](../../src/cli/doctor.cppm) and
[session tests](../../test/daemon/tools.py).
