# World state

The [world service](../../src/daemon/warframe/world.cpp) combines the
official feed with node information. Keep the provider refresh deadline,
the validity interval of a game event and the next visible clock change
separate. A cached mission can expire before the next download.

## News and events

The [world dataset](../query.md#columns-and-order) keeps the feed's section
names. Use `section=Events` for news and community announcements and
`section=Goals` for timed events. The latter may be empty.

```bash
retinue warframe query world 'section=Events' --fields section,index,data --limit 1
retinue warframe query world 'section=Goals' --fields section,index,data --limit 1
```

## Weekly rotation

`retinue warframe circuit` selects the current schedule at the query's
reference time. The raw world dataset retains the nested categories for
inspection. Compare both using the [query examples](../query.md#columns-and-order).
A continued query uses its original time even across a rollover.

## Watches

A watch registers demand; a pending provider refresh can serve multiple
readers. Withdrawing the last reader differs from a failed provider request.
A failure must respect retry policy even when another subscriber arrives.
Projection errors do not imply a successful empty rotation.

[World tests](../../test/daemon/world.py) | [Fissure and schedule projection](../../src/daemon/warframe/fissures.cpp)
