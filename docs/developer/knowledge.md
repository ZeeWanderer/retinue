# Warframe catalog

Start with [data sources](../data-sources.md). Each projection requests the
provider partitions it needs. An item lookup doesn't require a game; inventory
and mastery do. Inspect the dependencies and fields locally with
`retinue warframe datasets`.

## Partitions

- [Public exports](exports.md) provide equipment definitions, names and recipes.
- `src/daemon/warframe/catalog.cpp` resolves the community manifest and requested files.
- `src/daemon/warframe/reference` provides the item, Codex, enemy and drop tables.
- [World state](worldstate.md) supplies time-dependent facts.
- [Player data](player-data.md) supplies private observations.
- [Market and relic joins](entities.md) resolve component and reward identities.

Publish a complete validated generation. A failed refresh must not partially
replace a usable generation. Retiring decoded rows after their last reader
does not by itself change the underlying source revision. A late reply to an
earlier request cannot overwrite a newer generation.
