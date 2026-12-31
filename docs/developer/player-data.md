# Warframe player data

[term:InventoryChanges]: #inventory-snapshots-and-deltas

## Inventory snapshots and deltas

A full inventory establishes a baseline. An inventory change describes an
update relative to a known baseline; it cannot establish missing ownership
on its own. Keep observations from different game sessions separate.
Reject stale or incomplete updates rather than replacing known stock with
zeroes. A collector status update can change the available sources without
invalidating every equipment row.

The [projection owner](../../src/daemon/warframe/projections.cpp) retains
sanitized response data, synchronized native fields and typed facts. The
[archive contract](../../src/protocol/warframe/archive.cppm) separates
observation time from publication revision. Authentication material does not
belong in the archive. Player records and reports still contain personal
information.

For synchronized item stacks and recipes, the newer list determines which
rows exist. A unique match by item type (or instance ID for a pending recipe)
retains extra fields such as the original item name. A removed row stays
removed. The [player query projection](../../src/daemon/warframe/player.cpp)
keeps the individual source documents separate from this merged view.

## Offline use

The desktop and [player queries](../query.md#player-records) can load the
last completed observation with a new publication revision and its original
observation time. A new game lease suppresses the offline fallback until a
fresh sample arrives. In-game recommendations, rewards and kiosk badges
require live stock.

A source update can amend the saved snapshot while its complete inventory
is current. A subsequent count-only report does not replace that snapshot,
and a later account report cannot attach itself to the old inventory.

If there is no saved file yet, a full player watch starts empty and an
inventory query returns `BUSY`. An unreadable or damaged file is different:
full player and Foundry watches and queries that require inventory return
`STORAGE`. The daemon validates the compressed documents before publishing
any part of the observation. A new request can retry the read after one
second. Repairing the file does not require a service restart.

If the daemon cannot replace the archive, it reports a storage error instead
of returning a previous account's data. It retries the latest complete pair
up to twice. When the directory is writable, a marker beside the archive
keeps the older file out of use across restarts. A successful replacement
clears the marker. If the directory itself cannot be written, that protection
lasts only for the current service process.

## What to test

Use a synthetic inventory with configurations, mission rows, unknown fields
and credentials that must be removed. Inspect the stored record as well as
the query output. Repeat after disconnection, a worker restart and a new
session. See [player regression coverage](../../test/daemon/player.py).
