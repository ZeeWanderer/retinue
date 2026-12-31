# Query language and watches

`retinue warframe datasets` lists the available tables.
`retinue warframe datasets relics` shows types and marks fields that can be
absent, participate in plain-text search, or appear by default. With `--json`,
each field has a `default` flag. Look for `"source":"world"` to find world
activity views. When several views use the same provider section, such as
`baro` and `baro-items`, compare their fields to choose the right one.
The catalog is local; querying rows requires the service.

```bash
retinue warframe query relics 'era:Lith AND NOT vaulted:true' --fields name,grade,vaulted
retinue warframe query rewards 'rarity=Rare' --fields relic,name,ducats --order=-ducats --limit 10
retinue warframe query inventory 'owned>1' --fields item,owned --order=-owned
```

Quote the entire filter as one shell argument. The shell would otherwise
interpret operators like `>` and `|`.

## Equipment and mod properties

Filter or sort on a property without including it in the output. Use
`--fields` to display it. Missing values are distinct from zero.

```sh
retinue warframe query items 'total_damage>0' --order=-total_damage --fields name,total_damage,critical_chance
retinue warframe query items 'file:SortieRewards' --fields id,name
retinue warframe query recipes 'build_time>300' --fields id,result,build_price,result_count
retinue warframe query mods 'polarity=v' --fields name,description,max_stats
retinue warframe query drops 'rarity=Rare' --fields item,enemy,chance,source_version
```

Use `items` to see the original rows, including unnamed recipes, sortie
rewards and IDs that occur in more than one file. Use `codex` for a single
visible entry per ID. When an ID occurs in several files, the first value
for each property wins. Later definitions can fill missing properties. The
`file` filter matches any contributing filename. For example:

```sh
retinue warframe query items --export-file ExportSentinels_en.json
retinue warframe query codex 'file:Sentinels' --include-excluded --fields name,file
```

`category` can be derived from a filename. Use `product_category` to check
only the value supplied by the game. For recipes, `ingredients_count` counts the original
entries; `ingredients` counts distinct materials after combining quantities.

For mods, `effects` searches across ranks and `max_stats` gives the final
rank. Official upgrades take precedence. Community data fills missing
details for the same ID or supplies the list if upgrades are unavailable.
If the export index is offline, Retinue checks for a verified copy from
the same source before using the community list.
For enemies and drops, `source_version` is the provider release, if
known. It is not the page revision. Inspect `retinue warframe datasets items`
for the other properties, including abilities and recipe costs.

## Local catalogs

Use the service to query an unpacked snapshot without updating the managed
catalog. Paths are relative to the directory where you start the command.

```sh
retinue warframe query items --exports-dir ./official --export-file ExportWeapons_en.json
retinue warframe query codex --exports-dir ./official --include-excluded
retinue warframe query enemies,drops --knowledge-dir ./community
```

For `items`, repeat `--export-file` to select official files in order. With
no selection, provide the English exports for recipes, weapons, Warframes,
resources, gear, keys, relics and arcanes (`ExportRelicArcane_en.json`),
and sortie rewards. The same item can occur in more than one file.

`codex` reads the eleven English exports for weapons, Warframes, resources,
gear, keys, relics and arcanes, customs, flavour, regions, sentinels and
drones. `--include-excluded` and `--export-file` also work without a local
directory. `mods` reads `ExportUpgrades_en.json`.

`enemies` and `drops` read `WFCDEnemy.json`, either an array or an object
with an `entries` array. Use regular files, not symlinks. A missing or
invalid file fails that source without trying the network. Other sources
in a grouped query still run, using managed data where no override applies.

## Searching several sources

```sh
retinue warframe query default 'Volt'
retinue --json warframe query items,mods 'Prime' --fields name --limit 5
```

With no arguments, `query` searches the same public sources as `default`:
world, mods, items, codex, enemies and drops. `all` adds player, market,
diagnostics, incidents, captures and logs. **These can contain private data.**
In MCP, pass a single `dataset` or a `datasets` array. Private sources and
`all` require starting MCP with `--warframe-player` or `--player`.

Each source has its own field names, sort order, offset, limit and revision.
Grouped JSON returns a `results` array in the requested order, with duplicates
removed. A provider failure or unknown field on one source appears as an
`error` for that source alongside successful pages. A group with no successful
pages fails. Check the individual results before treating a search as complete.

## Expressions

| Expression | Meaning |
| --- | --- |
| `"critical chance"` | Phrase in searchable fields |
| `era:Lith\|Meso` | Alternative values of one field |
| `mastery>=8` | Typed comparison; also supports `<`, `<=`, `=`, `!=` and `>` |
| `expiry_ms<now+30m` | Before a relative time; epoch milliseconds and RFC 3339 also work |
| `mastery=null` | Missing rather than zero; invert with `!=null` |
| `(prime:true OR vaulted:true) AND NOT mastered:true` | Group conditions in the arsenal dataset |

An adjacent pair of terms means AND. Use `=` for equality and `~` for a substring,
for example `name~prime`. A colon uses the field's default: equality unless
`datasets` marks it as `:contains` (`"colon":"contains"` in JSON).
For example, `name:Offline` finds a mod called “Offline Mod”;
`name=Offline` does not. Text comparisons ignore case, including accented
letters, but do not remove accents. JSON path keys remain case-sensitive.
`!=` excludes matches, including any of the alternatives separated by `|`.
To exclude missing values too, add `field!=null`. Time offsets use ms, s, m, h, d or w.

On player, world and Market data paths, equality and substring filters use
the scalar's text. For a mission with 12 completions, `data.Completes~2`
matches and `data.Completes=012` does not. Inequalities compare numbers, so
`data.Completes>=012` matches. A typed count such as `completes` compares
numbers even for equality. Text and flag fields don't accept inequalities.

## Columns and order

`--fields` chooses and orders the output columns. A dotted path descends through
a dynamic field; numeric components index arrays from zero. `--order` takes up
to four comma-separated fields; prefix descending fields with a minus sign.
Nested numbers sort by value, including negative and fractional values.
Missing values sort last in both directions.

Without `--order`, player rows use type then name, drops use item then enemy,
and the other reference tables (items, mods, codex and enemies) use name.
Sorting happens before pagination. Text ordering ignores case; ties keep
their original order.

For example, `data.Items.0.Price` reads the first item's price, while
`data.Items.Price` reads the prices of all items. A `*` segment selects
each array element or object value. Quote paths containing `*` in the shell.
A comparison succeeds if any member matches; `!=` requires that none match.
Sorting uses the first non-null member. JSON output preserves all non-null
members in source order, or returns `null` if none exist.

Use `--offset` and `--limit` to page through the result. A single invocation
can request up to 5,000 rows per source (500 in MCP). Use `--limit 0` or MCP
`limit: 0` for the filtered total without exporting rows. Omitting the limit
returns up to 100 rows. Distinct invocations can see different revisions.
For a consistent multi-page MCP result, [continue by cursor](mcp.md#continue-a-query)
instead of repeating the query with a new offset.

```bash
retinue --json warframe query world 'section=EndlessXpSchedule' --fields index,starts_ms,expiry_ms,data.CategoryChoices.0.Category
retinue warframe circuit
retinue warframe query fissures 'expiry_ms>now' --order tier,-expiry_ms --limit 20
```

The Circuit command reads the projected weekly choices. Use the world query
when you need the source fields instead.

## World activities

```bash
retinue warframe query announcements
retinue warframe query calendar 'day=3' --fields season,day,summary
retinue warframe query alerts 'reward_text~Forma' --fields mission,node,reward_text
retinue warframe query archimedea 'archimedea=Deep' --fields mission_details,modifier_details
retinue warframe query archimedea-personal 'archimedea=Deep loadout-status=ready warframe~owned' --fields mission_details,elite_risks,suits
retinue warframe query baro-items --fields name,item
retinue warframe query archimedea-loadouts 'type=CT_LAB' --fields status,category,name,source,owned,offline,warning
```

Use `announcements` for news, `events` for timed activities and `calendar`
for individual days of a season. The separate `warframe calendar` command
shows the current schedule. Mission datasets such as `alerts`, `invasions`,
`voidstorms`, `sorties` and `archimedea` also expose source fields under `data`.

Search `reward_text` for alert and goal rewards, or `attacker_reward_text`
and `defender_reward_text` for invasions. These fields include quantities.
The original records remain available, for example under
`data.MissionInfo.missionReward`. Names depend on optional reference data;
an unknown item can appear as its game identifier.

For Archimedea, filter by `deviations`, `risks`, `elite_risks` or
`personal_modifiers`. The elite list contains only additional risks for
each mission. For example, `elite-risk~Ground` searches the extra risks,
while `mission_details` shows each mission with its faction and effects.
When two personal modifiers share a name, the label includes the game key.

`baro` and `prime-vault` describe visits. Their `-items` datasets list the
published offers. A missing stock list means stock is unknown, not that the
trader has nothing for sale. `teshin` uses the weekly UTC rotation.

If a world refresh fails, a one-time query can still show the last saved
response from that provider, even after a daemon restart. The terminal
labels it **Stale data**. JSON and MCP include `stale_observed_ms`, the
observation time in Unix milliseconds. This differs from `as_of_ms`, the
clock used for relative filters. A cached visit or offer may no longer
be available. Live subscriptions, notifications and explicit refreshes
never use these rows as a successful update.

`archimedea` is public. Two personal datasets add your equipment:

- `archimedea-personal` shows one row per challenge. Combine a mission or
  risk with a gear filter in a single query. The example above finds Deep
  Archimedea weeks with an owned Warframe. Check `loadout_status` and
  `loadout_warning` before relying on a prediction.
- `archimedea-loadouts` shows individual choices. Use `owned=true` to find
  equipment you have. Check `status` and `warning` for missing or unverified inputs.

Both require player access in MCP. After the game closes, `offline` identifies
a saved player snapshot. Check the world observation time separately: a stale
challenge may belong to an earlier week.

## Market prices

```bash
retinue warframe query market 'tags~mod' --fields name,slug,lowest_sell,highest_buy,quoted_at --limit 10
retinue warframe market 'name~primed' --limit 5
retinue --json warframe market 'slug=primed_flow' --refresh
```

`query market` reads the catalog and any prices the daemon already has. It
never requests orders. Use `data.i18n.en.name` for a provider field or
`data.quote` for the cached summary. A missing `quoted_at` means no quote;
a timestamp with no `lowest_sell` means the last check found no sellers.
Prices for a specific mod rank or relic refinement do not set the general price.

An unqualified term also searches provider data, including localized names.
Use `tag=mod` for one exact tag, `tags:mod` for part of a tag, or
`tag!=mod|arcane` to exclude either. Both `tag` and `tags` compare individual
tags, sort by the first, and display them together. Select `data.tags` to
keep the array. `ducats=null` finds missing amounts, not zeroes.

The catalog and price summaries survive idle periods and daemon restarts.
Reading a saved price does not reset its age. If the catalog is more than
a day old and cannot be refreshed, the daemon returns the saved catalog
with a warning (`stale_observed_ms` in JSON). Each price still has its own
`quoted_at`. A saved price is not a live offer; the daemon does not store
seller contacts in this cache.

`market` selects rows first, in name order unless you specify `--order`.
More than 20 matches require an explicit `--limit` (maximum 100). Use
`--limit 0` to count without requesting prices, or `--offset` to skip matches.
The daemon can reuse a price for 60 seconds. Increase that window with
`--ttl` in seconds or use `--refresh` to request a new observation.
Both respect provider limits. A failed lookup shows the previous price as
`stale` or reports `unavailable` if there was none. In JSON, check `failed`
and each row's `error`. The command fails if every selected lookup fails.

## Player records

```bash
retinue warframe player 'type:player_profile' --fields player_level,focus_capacity
retinue warframe query player 'collection:Missions' --view raw --fields origin,data --limit 5
retinue warframe query player 'type=player_loadout active=true' --view typed --fields id
retinue warframe player 'origin=inventory.collected_at' --view raw --fields data
```

`--view` selects auto, typed, raw or both. A raw row preserves the shape of
sanitized source data. Typed rows name frequently used values. Both can include
two representations of the same record: don't sum them. With no filter or
projection, `retinue --json warframe player` exports a full snapshot. Treat it as
private. After the game exits, the same commands read the last saved inventory.
Use the `live` and `updated_ms` columns to distinguish it from a current
observation. See [player data](developer/player-data.md).

To find unfamiliar fields, start with a bare word and request the matching
records. For example, `retinue warframe query player Completes --view raw --fields origin,data --limit 5`
searches nested field names as well as values. Use a field comparison such as
`data.Completes>=7` for a numeric threshold.

Typed mission and equipment names use locally available catalogs. When a
label is missing, search by the underlying tag or item ID. A typed progress
record can match a zero filter even if the game omitted the counter. Use
`--view raw` to check which fields were actually present.

Use `instances` to list equipment copies and `configs` for saved configurations.
`equipment_choices` includes copies with no configuration, with a null index
and upgrade count. An index of zero is a real configuration.

## Diagnostics and captures

```sh
retinue warframe query diagnostics 'kind=friendly_name' --fields identity,collection,scope
retinue warframe query diagnostics 'kind=asset_decode' --fields scope,identity,count,last_seen
retinue warframe query incidents 'resolved:true' --order=-resolved_ms
retinue warframe query logs 'application=companion level=warn' --fields timestamp_ms,event,message,path
retinue warframe query captures 'source=capture_result' --fields job,state,written_bytes
retinue warframe query captures 'source=game_metadata' --fields state,updated_ms,revision,error,data.pools
```

`diagnostics` lists unresolved problems, not past failures. It checks the
live or saved inventory against the catalog before applying your filters.
If the catalog is unavailable, look for a `source_health` row. Results from a
previous check of the same inventory carry `stale_observed_ms` in JSON.

The daemon tracks download failures (`asset_fetch`) separately from images
that a client couldn't display (`asset_decode`). A successful download can
clear a download failure, but only the client that reported a display problem
can clear it by decoding that image. Check `scope` to distinguish the desktop
from the companion. `count`, `first_seen` and `last_seen` describe observations
of the current problem. Reading the same page doesn't increment the count.

`warframe incidents` and `doctor` show unresolved failures. The `incidents`
query also includes up to 1,024 recently resolved episodes. Each row
summarizes one episode. For earlier failure reasons, use
`retinue warframe incidents --history` or `retinue poe2 incidents --history`.
In Inspect, `daemon get incident-history` returns the Warframe query;
add `--game poe2` for the PoE2 [incident timeline](developer/health.md#incident-history).

To check a startup failure without connecting to the daemon, read the
local files directly:

```sh
retinue logs all --lines 20
retinue --json logs companion --file ./companion.log
```

This shows the last complete entries of each active file in file order
(50 per file by default, up to 1,000, within the last MiB). Choose
`daemon` or `companion` for a single file. A missing file is distinct from
an empty one. A read error returns a nonzero exit status without hiding
the other file's results.

For filtering and archived events, `retinue warframe query logs` shows
individual events, newest first. Unlike incidents, old warnings
remain visible after recovery. It reads the last MiB of each active file and
its rotations (two for the daemon, one for the companion). A missing file
adds no rows. If one source is unreadable, `log.unavailable` marks the gap.
The query fails if no source can be read and one was inaccessible.
A line still being written is not a complete event. Use `timestamp_ms=null`
to find undated lines and `data.pid` to select a companion process.

Setting `WFCOMPANION_LOG` for the companion also writes new events to that
location. The daemon can still read the standard journal. Old events from
the custom file aren't copied back. A managed service with its own absolute
override reads that location instead. Query arguments cannot select a file.

`captures` separates the latest request from the last completed result.
`expires_ms` ends the wait for a reward screen, not the recording itself.
It is null for older jobs without a recorded deadline. An abandoned request
can expire without a result. A saved job with `current=false` does not run again.

The collector reports whether the observation belongs to the active game.
The equipment cache has its own file timestamp and content revision. A failed
read can leave an older cache available, so check `error` even when the state
is `cached`.

## Watches

```bash
retinue warframe fissures --watch
retinue warframe calendar --watch
retinue warframe foundry --watch
retinue poe2 session --watch
retinue poe2 events --watch
```

Each command follows one feed until interrupted. A watch is not a saved alert.
For delivery with the desktop closed, use [persistent notifications](daemon.md#notifications).

To compare several world queries, give each its own `dataset:filter`
or just a dataset name:

```bash
retinue --json warframe watch 'fissures:tier=Lith' 'fissures:tier=Neo' 'baro:expiry_ms>now' --interval 30
retinue warframe watch 'archimedea-personal:loadout-status=ready' --fields name,risks,loadouts
```

The first snapshot includes all results. Subsequent snapshots report changes
for each query independently, in argument order. Use `--always` to see
unchanged results or `--once` for one snapshot. The interval defaults to 60
seconds. Time filters are checked even when the daemon can reuse a response.
Each sample uses one clock. Results from the same world feed must agree on
`world_revision`, even if their query revisions differ. If the feed changes
during a read, Retinue retries once, then reports an error without replacing
the last good comparison. Separate trader stock can still update.

For announcements, `retinue warframe query announcements --lang de` selects
the German message before filtering or sorting. The same option works with
`watch`; the MCP query tool calls it `language`. English is the default. When
the requested language is missing, the first nonempty message is used.
This does not change item or mission names in other datasets.

To follow changes to a [saved observation](data-sources.md#world-and-trader-files)
instead, pass `--world-file` for world datasets or `--trader-file` for
`trader-items`. Polling checks the file again, so another process can replace it.
For example, to check for changes every 10 seconds and request a new world file
when it reaches five minutes old:

```bash
retinue warframe watch fissures cycles --world-file ./world.json --interval 10 --file-ttl 300
```

In JSON, each entry in `specs` has a zero-based `index`. Compare `rows` with
`previous` using the `added`, `changed` and `removed` IDs. With `--fields`,
only selected values are compared; `id` is always included. A stale or failed read,
duplicate IDs or more than 5,000 matches leaves that query's last complete
result intact. The next successful comparison reports `recovered`.

Without `--watch`, `retinue poe2 session` and `retinue poe2 events` can
show the last observation and recent changes after the game exits. Check
the timestamp and the offline label (or `historical` in JSON). An observed
account, league or panel state describes that moment, not a current connection.
Live session totals and XP rates do not resume from that record.
