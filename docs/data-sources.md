# Warframe data sources

One service supplies the overlays, desktop and terminal. Reading a table
can trigger a download. Merely installing the service is not a request to
download every available catalog.

| Data | Provider | Example |
| --- | --- | --- |
| World events, cycles, fissures, weekly rewards | Official world state and WFCD node names | `retinue warframe circuit` |
| Definitions, names and recipes | Warframe PublicExport | `retinue warframe query recipes --limit 5` |
| Community item details, enemies and drop information | WFCD items and drop tables | `retinue warframe query enemies --limit 5` |
| Item slugs, listings and quotes | Warframe Market | `retinue warframe datasets market` |
| Build discovery | Overframe | Build Planner |
| Inventory, mastery and loadouts | Local companion observations | `retinue warframe player --limit 5` |

## Automatic refresh

Catalogs load in parts. A successful index lookup does not mean every partition
has downloaded. Listings, quotes, image files and live events have different
lifetimes. A displayed cached value is not necessarily a live result.

## Manual updates

Name one or more sources. The command validates the whole list before starting,
skips duplicates and continues after individual failures. With multiple sources,
`--json` reports a result for each. Any failure sets a nonzero exit status.

```bash
retinue warframe refresh recipes
retinue --json warframe refresh nodes languages star-chart
retinue warframe refresh trader
retinue warframe query trader-items --fields name,credits,ducats
```

| Source | Effect |
| --- | --- |
| `recipes` | Check the official index and update Foundry recipes. |
| `manifest`, `weapons`, `warframes`, `resources`, `upgrades` | Check a particular official file. The manifest lists images, not their pixels. |
| `exports` | Check all 16 official files against one index, including recipes. |
| `community` | Check the WFCD item manifest. Files load on demand. |
| `wfcd` | Verify and cache the community partitions used for items, mods, relics and enemies. |
| `nodes`, `languages`, `star-chart` | Update node names, translated labels or Star Chart mastery values. |
| `world` | Refresh live world state, including scheduled visits. |
| `trader` | Refresh the independent inventory used by `trader-items`. |

With no source or file, or with `all`, the command requests `nodes languages exports wfcd
star-chart`. This may download substantial data. Add `world` or `trader` separately
for time-sensitive feeds. The `baro-items` table shows only stock embedded in the
visit. A missing manifest there does not imply an empty trader inventory.

A failed provider check does not count as a successful refresh. On a later read
the daemon may still have a saved result. A recovered trader response carries
`stale_observed_ms` in the [JSON query output](query.md).

## World and trader files

Use separate files to compare observations without changing the live feed or
sending alerts. Each flag selects its source, so this command downloads only
world state and trader stock:

```bash
retinue warframe refresh --world-file ./world.json --trader-file ./stock.json
retinue warframe query fissures --world-file ./world.json
retinue warframe query trader-items --trader-file ./stock.json --fields item,credits,ducats
```

Choose distinct regular files. A successful refresh replaces the corresponding
file with validated JSON. If one source fails, its file stays intact and the
other can still update. Only the terminal can write these files.
An [MCP host](mcp.md#access) can bind them for reading at startup.

Queries and [watches](query.md#watches) read the file without updating it unless
you add `--file-ttl` (seconds, minimum 60). The interval starts at the file's
modification time. With this option a missing or expired file triggers a refresh.
If the provider is down, a direct query can still return the old file with
`stale_observed_ms`. Without a usable file, the query fails. It never
substitutes the daemon's managed observation.

Refreshing public catalogs cannot update the player's inventory. For that,
start Warframe with the [companion](companion.md) and enter the Orbiter.
See [saved data](daemon.md#first-start-and-upgrades) and
[queries](query.md) for details.
