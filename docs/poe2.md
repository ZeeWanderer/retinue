# Path of Exile 2

`poe2companion` reads the running game's memory and publishes character, XP, gold,
life, area and panel state to Retinue's daemon. Observation runs once per second;
changed snapshots are published immediately.

## Steam Launch

After [installing Retinue](installation.md), set **Path of Exile 2 >
Properties > General > Launch Options**:

```text
poe2companion launch -- %command%
```

The launched command, arguments and exit status are preserved. Observer failure
does not terminate the game. Use `poe2companion` for release rendering performance
or `poe2companiond` for debug diagnostics. Rebuilding the same flavor reloads
the companion once open panels are closed, without restarting the game.
The XP line and corner button do not delay reload. Set
`POE2COMPANION_DEV_RELOAD=0` to disable reload.

To attach separately to an already running game:

```bash
poe2companion watch
```

`watch` is the default command. Use `--pid PID` to select a particular process.

## Inspect

On KDE Wayland, hover an item and press **Alt+Q** to see its properties, modifier
rolls and known tiers without a price search. Weapon DPS is for the item, not
your character. Potential tiers depend on locally available catalog data.
**Wiki** opens a lookup for the base item or named unique.

On an identified Waystone, select a modifier to see its tier, roll range
and warning rule. Choose
**Any roll**, or adjust the number and choose **At least** or **At most**.
The rule follows the modifier across tiers. Multi-line modifiers share one
rule. Select the rule and choose **Off** to remove it.

Matches appear in red. If modifier data is missing or outdated, Inspect
refreshes it while the item is visible. This downloads public data without
sending the item or running a trade search. **Unchecked** means Inspect
could not verify that modifier, not that it passed your rules.

**Alt+Q** and **Alt+E** replace the current panel. **Escape** closes it.
Both shortcuts work only while the game has focus. KDE may ask permission to
copy item text.

## Settings

Press **F9** in game to change UI scale, toggle the XP display or open the
session recap. With Inspect or Evaluate open, **F9** toggles its gear menu.

Enable **Corner button** for a translucent gear at the top right during play.
It hides while game panels are open. Only the gear intercepts clicks.

## XP Per Hour

Open **Settings** and turn on **XP per hour**.
Close the panel to see your pace and estimated time to the next level.

The first rate needs a minute of observations. It measures progress from
the lowest sampled XP over the last hour, so it can differ from net XP
after a death. No estimate appears at zero pace. The line hides while
another panel is open, the game is unfocused, or readings are stale.

## Session Recap

Choose **Session recap** in Settings to compare this session with
the current area. It works even when the XP line is off. Net gold includes
spending, and deaths count only observed transitions to zero life. A dash
means a reading is unavailable.

Changing areas starts a new area column. Reloading the companion keeps the
session. To clear both columns and the hourly rate, select **Restart session**
and confirm.

## Market

Press **Alt+M** and choose **New search**. Type part of an item name or
base and select a match. A base includes all rarities. Set **Max price**
and choose a currency, or leave the amount blank for no limit.
**Exalted Orb Equivalent** includes other currencies. Select **Exalted Orb**
for listings priced in that currency alone. Press **Search** to see listings.
Use the trade link for purchases.

From a search or **Evaluate**, press **Alt+M** and choose **Save current filters**.
**Run** searches the currently selected league. **Edit** lets you rename,
move, replace or delete a favorite.

Choose **Folders** to browse or create a folder. **Save current filters**
saves into the selected folder. To move a favorite, choose **Edit**, then
**Change folder** and **Save**. Removing a folder keeps its searches in
**Unfiled**.

Favorites store the selection, filters and any copied item text in
`$XDG_CONFIG_HOME/retinue/games/poe2/companion/market.json`.
They don't monitor listings. If an item or modifier is no longer available,
the search stops instead of dropping the filter.

## Evaluate

![Evaluate overlay with item filters and an estimated value](images/poe2companion-evaluate.webp)

On KDE Wayland, hover an item and press **Alt+E**. Companion copies its item text,
opens the in-game **Evaluate** panel, and resolves searchable attributes using current trade
metadata. It selects your character's trade league when you switch characters;
manual choices persist between items. If detection is unavailable, it retains a
valid selection or uses the trade API's first league. Click modifiers to include them,
adjust their ranges, then select **Search** or press Enter outside a numeric field.
Crafting bases, identified uniques and categories outside equipment, jewels and
maps search automatically when trade rate usage is below 75%. Other items wait
for Search. League detection does not require an account login.

The results table grows to fit the available height. The panel fetches
asking-price listings in batches of ten. Scroll with the wheel
or drag the results scrollbar; approaching the end loads more.
Hover an equipment row to compare the listed item's stats with your own.
The preview follows the row under the pointer as you scroll.
Click **Price**, **Listed**, or an item-stat heading to sort the full trade search.
Weapon listings show DPS; gem listings show level, sockets and quality. When
buyout and in-person listings appear together, hover the icon beside a price
to see the trade method.
Sorting keeps the previous rows visible until updated listings arrive. Recent
listing details can be reused within the same league; **Refresh** asks for fresh
prices. A failed update keeps the table and shows an error beside its count.
Rate-limit countdowns disable requests until they can resume.

The scales icon opens the full
search on the trade website. Search defaults to **Instant Buyout**, matching the
reference provider. Settings and result selectors offer status, currency and
listing-age filters. Unresolved modifiers remain readable without range controls;
hover for the reason. Equivalent trade IDs are searched as alternatives, and
repeated stats are combined. English equipment, skill gems, currency and quest
item text is supported. Items absent from the current trade catalog remain
readable but cannot be searched. For an unidentified unique with several possible
names, select the one you want to price. This does not identify the item.

Supported equipment also requests an **Estimated Value** automatically, independently
of Search. It shows Exalted Orbs, a price range and reliability when available.
This sends normalized item properties and modifiers to `prediction.poeoverlay.com`,
without account details, inventory location, credentials or raw clipboard text.
Estimates use the whole item, not selected search filters. Editing filters does
not re-estimate. Results are cached for ten minutes; unavailable models or
unsupported items leave the plaque hidden. Search still works. Estimates are
not guaranteed sale prices. Click **Estimated Value** to request price factors.
**Apply suggested filters** adds matching modifiers without resetting your edits.

For exchange currencies, **Stock** shows the copied stack size. The minimum
starts at that value; edit the side fields to change the range. The chart
total follows the minimum. Offers show the unit price and available stock.
The copy button puts the exact price ratio on the clipboard as a trade note.
A chart appears when at least two
recent prices are available. It shows the change between the first and last
samples in the past seven days, not a prediction based on current listings.
The daemon requests a league-wide feed from `cdn1.poeoverlay.com` without
sending the item. Missing history does not prevent searches.

Gem level, quality and socket filters are selected initially. Click an attribute's
text to include or exclude it; excluded numeric fields are disabled. Excluding a
filter preserves its edited bounds. Rarity and item-level controls sit beside
the item; condition labels such as **Modifiable** toggle their search filters.
**Quick Price** defaults for ordinary rare items and selects up to four ranked
properties or modifier groups. Weapon DPS, attack speed, critical chance and
defence properties can be used as filters. Local modifier scores transfer to
their properties when the catalog resolves their internal identities; the source
modifiers are then excluded from profile selection. Modifiable weapon/defence
values use quality normalization, matching the reference provider.
**Crafting Base** matches the base, item level and fixed modifiers;
**Exact Match** defaults for uniques and unmodifiable items. **Broad (-10%)** keeps
the selection and relaxes variable bounds. Switching profiles does not submit a
search or save a category preference. Broader pseudo-stat merging remains
unsupported; unresolved modifiers are never silently included. Incomplete catalog
joins can leave a property unranked; it can still be selected manually.

Escape closes an open menu first, then the panel. The close button closes the
panel directly. Moving outside returns pointer and
keyboard input to the game without closing the panel or requiring a click.
Alt+Tab preserves the evaluation; returning restores it without grabbing keyboard
focus. Numeric fields support caret navigation, drag/Shift selection and
Ctrl+A/C/X/V. Focus selects the number; clicking again places the caret.
Tab/Shift+Tab moves between included bounds without selecting other filters.
Drag the title or empty title-bar space
to move it; only the league name opens the selector. Zoom is in **Settings**, in
5% steps. League, search status, scale and HUD settings persist in
`$XDG_CONFIG_HOME/retinue/games/poe2/companion/evaluate.json`.
Use `--no-overlay` for observation without desktop integration.

For a deterministic cropped preview, without the game or a desktop session:

```bash
poe2companion preview --output /tmp/evaluate.png --scale 1.25
```

`--input FILE` accepts an evaluation/results JSON fixture; `--width` and `--height`
set the simulated output size. An optional `editor` object with `modifier` index,
`bound` (`minimum` or `maximum`) and `select_all` previews an active field.
An optional `menu` (`settings`, `rarity`, `status`, `currency`, `indexed`) opens
that menu. This uses the live overlay's renderer.

`--full-frame` keeps the requested canvas size and writes a JSON geometry sidecar.
`--state` includes `xp`, `session`, `inspect`, `market`, `market-folders`, `market-edit`, `market-search`,
`market-results`, `ready`, `searching`, `results` (default), `listing-preview`,
`empty`, and `search-error`.
`make previews-poe2 PREVIEW_MEDIA=image` renders native and reference states at
1080p and 1440p under `previews/poe2/<resolution>/`.

## Status And Events

```bash
retinue poe2 companion status
poe2cli doctor
poe2cli diagnostics events
poe2cli diagnostics status --json
```

`poe2cli` is the game-scoped alias for `retinue poe2`. Status shows the observer,
process, current snapshot and read failures. Events track state, character, XP,
gold, area, panel changes and observed deaths. Missing or invalid reads remain
unknown. The daemon retains the snapshot and at most 128 events in
`$XDG_CACHE_HOME/retinue/games/poe2/session.json`; stored data alone does not mean
the game is still running.

## Memory Diagnostics

```bash
retinue-inspect poe2 adapter
retinue-inspect poe2 snapshot --output research/poe2-capture
retinue-inspect poe2 replay research/poe2-capture
```

`adapter` checks the installed Steam executable, or one supplied with `--exe PATH`,
without a running game. It checks each group of bindings separately. A successful
check means the reader found a plausible layout, not that live values are valid.
`poe2cli doctor` checks the installed executable and required component getters
even with the game closed. Enter the game with a character to check live observations.
The reader locates the name, level and XP fields using the game's labeled character
diagnostics. XP must fit the reported level. If it cannot be verified, `doctor`
reports the XP failure separately. The next valid reading restarts the hourly
rate calculation without clearing session totals.

`snapshot` uses the same reader as the companion; `--output` saves
the reads for offline replay in a new private directory. See the
[inspector guide](wfinspect.md) for generic memory queries.

`poe2companion paths --json` reports its used directories; `retinue paths` includes
the daemon-owned session cache.
