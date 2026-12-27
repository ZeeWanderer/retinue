# WFCD Parser Comparison

This comparison identifies useful semantic differences; it is not a requirement to copy WFCD.
Reference snapshot:

- WFCD `warframe-worldstate-parser` at `96b681afd03c7141ed5e21b058de11149284fbb2`
- WFCD `warframe-worldstate-data` at `957f213ddcf3c1ec0e8556fc323ee8cd9a646d19`
- official PC worldstate generated at `2026-07-15T15:50:45Z`, build
  `2026.07.11.15.28/7fwjVVacxcBzO-xahK2RZg`

The WFCD parser is a reference for this comparison, not a build or runtime dependency.
The findings below describe the dated snapshot. For today's fields and projections,
see [World state](worldstate.md) and `retinue warframe datasets`.

## Open Parsing Mismatches

### Events and news

In the official feed, [`Events` contains news and community posts, and `Goals` contains
timed events](worldstate.md#news-and-events). The
historical commands exposed these sections as `events` and `goals`, so their names did not match game
semantics. WFCD maps them to `news` and `events`.

A correction needs a `news` command, `events` backed by `Goals`, and a deliberate compatibility
policy for the existing names.

## Incomplete Views

| Current type | Meaning | Missing projection |
| --- | --- | --- |
| `season_info` | Nightwave | active challenges, reputation, challenge kind, expiry |
| `project_pct` | construction progress | Fomorian/Razorback labels and percentage formatting |
| `syndicate_mission` | syndicate mission and bounty schedule | jobs and reward pools need additional static/export data |

`archimedea` is no longer part of this list. `Conquests` is projected into Deep and Temporal
Archimedea entries with missions, factions, deviations, risks, personal modifiers, windows, and
query fields.

Circuit choices use `EndlessXpSchedule[].CategoryChoices` under `EXC_NORMAL` and `EXC_HARD`.
The [`retinue warframe circuit` command](../cli.md) selects the active `[Activation, Expiry)` window at query time,
including when the indexed snapshot is cached. Boundary tests cover weekly rollover.

## Unexposed Data

- `WeeklyVaultBonusRewards`: clan weekly initiative region and reward thresholds
- calculated cycle views for Earth, Cetus, Cambion, Vallis, Zariman, and Duviri spiral; epoch
  constants need transition-boundary tests
- selected `Tmp` values such as Kinepage, sentient outpost, faceoff bonus, and charity event state

`Tmp` is an embedded JSON string and is less stable than normal worldstate fields. Add typed
projection only for a concrete command or query field with fixtures.

## Deliberate Differences

WFCD is a semantic reference, not complete ground truth. The original CLI indexed official fields absent
from the reviewed WFCD parser, including `Descents`, `ExperimentRecommended`, and
`FeaturedGuilds`. Combining `ActiveMissions` and `VoidStorms` for fissure
presentation is also a local choice rather than a parser-correctness requirement.

## Priority

1. Correct [`Events` and `Goals` naming](#events-and-news) with fixtures for both shapes.
2. Add a structured Nightwave view.
3. Add clan weekly initiative and labelled construction progress.
4. Add calculated cycles with transition-boundary tests.
