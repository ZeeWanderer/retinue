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

## Reporting a failure

Keep a failed read distinct from an empty dataset. Name the specific operation
and report a concise reason. A fallback supplying useful output does not
turn the failed reader into a verified success. For example, a successful
price lookup does not verify the currently hovered item. Use the same check
identity on recovery so a successful rerun can resolve the incident.

Compare `retinue warframe status` with `retinue warframe incidents`.
See [terminal reporting](../../src/cli/doctor.cppm) and
[session tests](../../test/daemon/tools.py).
