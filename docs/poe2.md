# Path of Exile 2

`poe2companion` reads the running game's memory and publishes character, XP, gold,
life, area and panel state to Retinue's daemon.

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
poe2companion
```

Use `--pid PID` to select a particular process.

## Inspect

On KDE Wayland, hover an item and press **Alt+Q** to see its properties, modifier
rolls and known tiers without a price search. Weapon DPS is for the item, not
your character. Potential tiers depend on locally available catalog data.
**Wiki** opens a lookup for the base item or named unique.

Open **F9 → Waystone warnings** to choose modifiers before you find a
Waystone. Select a row to toggle it, then **Save**. **Add suggested** enables
the seven starting warnings without replacing your other rules or limits.
**Clear all** turns off every warning, including the starting ones.

On an identified Waystone, select a modifier to see its tier, roll range
and warning rule. Choose
**Any roll**, or adjust the number and choose **At least** or **At most**.
The rule follows the modifier across tiers. Multi-line modifiers share one
rule. Select the rule and choose **Off** to remove it.

Matches appear in red. If modifier data is missing or outdated, Inspect
refreshes it while the item is visible. This downloads public data without
sending the item or running a trade search. **Unchecked** means Inspect
could not verify that modifier, not that it passed your rules.

**Alt+Q** and **Alt+E** select the item view. **Escape** dismisses the front panel.
Both shortcuts work only while the game has focus. KDE may ask permission to
copy item text. If the game supplies no item or the text isn't recognized,
a brief notice fades out. It doesn't capture clicks or delay
reload. Hover the item and try again.

## Settings

Press **F9** in game to change UI scale, toggle the XP display or open the
session recap. Settings is a separate window. Opening it preserves the current item and results.
Choose **Evaluate profiles** to [customize search defaults](#evaluate-profiles).

In **Keyboard shortcuts**, click a binding, press the new shortcut and
choose **Save**. **Defaults** fills in the suggested keys without applying
them. Choose **Cancel** to keep your current bindings. A shortcut already
claimed by another application is marked in the list. **F9** and **Esc**
stay fixed. The shortcuts below are defaults; enable each wheel in its own
panel before using it.

**Trade website** sets the language of result links and Market exports.
It doesn't switch markets, translate item text or change saved searches.

Enable **Corner button** for a translucent gear at the top right during play.
It hides while game panels are open.

**Tips** shows your shortcuts for Evaluate, Inspect and Market as you play.
Close a tip to dismiss it, or use the shortcut to retire related tips.
Tips start on for new installs. Turn them off and back on to reset them.
Only the close button, corner gear and trade alert accept clicks on the HUD.

## Notes And Images

Open **F9 → Notes and images → Add note**. Give it a name and enter or
paste Markdown. **Enter** starts a new line. **Ctrl+S** or **Ctrl+Enter** saves.
Reopen the notebook to pick up changes made outside Retinue. If the file
changes while you edit, Retinue keeps your draft and refuses to overwrite it.
For a cheat sheet, change **Markdown** to **Image** and enter the absolute
path to a local PNG, JPEG or WebP file. Keep the file in place.

Turn on the optional **Shift+Space wheel** in Notes. With the panels closed,
hold **Shift+Space**, point at a note and release **Space** to open it.
Release in the center to cancel. The wheel shows the first ten notes;
use **Move up** or **Move down** in a note to change the order.

## Stash Searches And Commands

Open **F9 → Stash searches and commands**. Save up to ten stash searches
and six chat commands. **Copy** preserves the exact text, including regular
expressions. Paste it into stash search or chat yourself. Retinue doesn't
send commands or select a stash tab.

**F9** toggles Settings without closing the preset editor. The Settings
link brings an open editor to the front. **X** or **Escape** cancels an
unsaved edit first; press it again to close the list. Switching between
Stash searches and Commands also discards the unfinished edit.

Each tab has an optional wheel. With the panels closed, hold **Alt+Shift+F**
for searches or **Alt+Shift+Q** for commands. Point at an entry and release
the letter to copy it, or release in the center to cancel. You can also assign
**F5–F8** or **F10–F12** to copy one preset directly. Shortcuts start disabled.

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

Turn on **Area log** to show the current area's level and identify Well
of Souls and Expedition logbook visits. Retinue checks the last 256 KiB
of the client log when enabled. If the latest area doesn't match the game,
the recap keeps the name alone until the next matching visit.

**Areas** shows the last 12 completed visits, newest first. The time
bar separates towns and hideouts from other areas. Loading and unclassified
time stay gray. Turn on **Mini** for a click-through summary during play.
Every 15 seconds Mini cycles between session totals, the last four completed
visits and the last four offers you marked **Done**. Empty pages are skipped.
Prices are the quoted amounts, not verified earnings.

**Trades** shows up to 128 offers marked **Done** in the current session. The totals include
older trades from this session. Click the currency at top left to switch
between Exalted, Chaos, Annulment and Divine Orbs. Net is estimated sales
minus purchases at current rates, not a change in stash value.

The count shows how many trades could be valued. Trades from another
league, missing prices and prices without a current rate for every currency are
excluded from the estimate. Their original quotes stay visible.

Use the **AFK** button to choose **Mini**, **Full** or **Off**. These
click-through views appear when the game reports AFK in its log. On return,
Full disappears immediately and Mini closes after 2.5 seconds. Leave the
separate **Mini** switch off to see the summary only while away.

Reloading keeps XP and area progress, but not trade history.
**Restart session** resets the totals, visits and hourly rate after the
service confirms the restart. Earlier trades leave the recap but remain in
**Trade offers → History**, along with dismissed offers. **Clear history**
removes those records and resets trade totals. Neither action removes
pending offers.

## Trade Offers

Choose **F9 → Trade offers → Listen**. Incoming and outgoing
whispers appear beside the inventory. **In Area** means the trader
joined your area. Outside town or a hideout the list collapses to
items and prices. Click a row for stash coordinates and more actions.

Drag the title bar and choose **Pin** to lock the position. Under
**Trade offers → Window**, choose when to show the window, switch to
**Compact** for tighter rows, or grow the list from the bottom. Adjust
its maximum height and collapsed background opacity there. **Never**
hides the window without stopping the listener.

**Invite**, **Trade** and replies copy text. Paste it into game chat
to send it. **Done** and **Dismiss** move the offer to **History** as
completed or dismissed. Neither changes anything in the game.

Enable **Copy party command on Done** to copy `/kick <buyer>` after a sale
or `/leave` after a purchase. This also applies to the keypad shortcut.
You can copy the command later from **History** without enabling the setting.

Under **Trade offers → Replies**, edit **Wait**, **Interested?**, **Sold**
and **Thanks**, or add up to eight **Incoming** and eight **Outgoing**
messages. Hover **Whisper** to pick a message. Click **Whisper** itself
to copy just the recipient.

Use `{trader}`, `{itemname}`, `{price}`, `{area}` and `{player}` for the
other player, item, quoted price, current area and your character.
Missing values appear as **N/A**.

The gold edge marks the selected offer. Scrolling doesn't change the selection.
Hold **Ctrl** and use the numeric keypad while the list is open. Rebind
these in **F9 → Keyboard shortcuts**.

| Keypad | Action |
| --- | --- |
| 7 / 4 | Previous / next offer |
| 0 | Switch between incoming and outgoing |
| 6 | Show or hide the stash marker |
| 8 / 9 | Copy invite / trade request |
| 5 / 3 | Copy a wait / sold reply for a buyer |
| / | Copy the command to visit a seller's hideout |
| `*` / `.` | Mark done / dismiss |

With the stash open, choose **Copy item** on an incoming offer and paste
into stash search. **Copy type** searches for the base instead, when the
Market catalog identifies it. Neither button changes tabs.

For a sale with coordinates, open the named stash tab and click **Locate**.
Set **In folder** and **Quad** to match the tab. The marker uses the
keyboard and mouse layout and lets clicks through to the game.

**Offer sound** and **Arrival sound** set separate volumes for new buyers
and traders joining your area. These use Linux desktop sounds through
`canberra-gtk-play`. The list works without it.

Trade offers, AFK recap and Area log are independent and off by default.
They share a reader for `logs/Client.txt` beside the game executable. If that
file is absent, Retinue tries `logs/KakaoClient.txt`. Only new lines can
trigger offer or AFK notifications. While any of these features is enabled,
`retinue poe2 doctor` reports `client_log` separately from game state.
The Session recap and Trade offers titles show when a requested log is
pending, missing or unreadable. The settings stay enabled. In `doctor`,
a missing file is untested; a read error is a failure.
Retinue keeps up to 32 offers in memory. Disabling offers,
switching characters or reloading the companion clears them.

## Market

Press **Alt+M** and choose **New search**. Type part of an item name or
base and select a match. Narrow a base by rarity, or select a unique by name.
Set an item level range, price limits and currency as needed. Leave either
bound blank for no limit. Clear **Group by seller** to see multiple listings
from the same seller.
**Exalted Orb Equivalent** includes other currencies. Select **Exalted Orb**
for listings priced in that currency alone. Press **Search** to see listings.
Use the trade link for purchases.

Choose **Add stat** and search by words or source (for example, `life explicit`).
Choose an option or enter a range. Leave both bounds blank to accept any roll.
Click a stat to disable it without losing its values, or **X** to remove it.

**And** requires every enabled stat in the group. Use **+ Group** to combine
rules. For example, require life in the first group, then add fire and cold
resistance to a **Count** group with a minimum of 1. Use **Not** to exclude
unwanted stats. The arrows beside the group number switch groups.

When a listing has stat IDs, click **+** beside its price to add those stats
as a new **And** group. Rolls are left blank. Review the options and bounds,
then press **Search**.

### Exchange

Press **Alt+M** and choose **Exchange**. Select what you can pay under
**Have** and what you want to receive under **Want**. Each side accepts
multiple items. Set optional stock limits and press **Search**.

**Group by seller** turns on when you select multiple wanted items.
Each row shows one offer. For a single pair, sort by price per unit or stock
without repeating the search.

### Trade links

Press **Alt+M** and choose **Links / import**. Paste a PoE2 trade query URL
and choose **Load filters**. Check the draft in your current league, then
press **Search**. Short links to an existing results page don't include
filters. Unsupported filters leave your current search unchanged.

To share an item or Exchange draft, open **Alt+M** → **Links / import**,
choose **Create link**, then **Copy link**. Links include disabled stats,
but not the results or their sort order.

### Sharing favorites

In **Alt+M**, choose **Edit** beside a saved Market search, then
**Share favorite** and **Copy code**. For a folder, choose **Folders**,
**Edit**, then **Share folder**. A folder code includes its subfolders.
Keep item searches and Exchange searches in separate folders. Favorites
saved from copied Evaluate items stay local.

To import, select a destination in **Folders** first. Open **Links / import**
and paste the code. Check the name, counts and destination, then choose
**Import**. Matching folder names get a suffix. Importing never runs a search.

### Saved searches

From a search or **Evaluate**, press **Alt+M** and choose **Save current filters**.
**Run** searches the currently selected league. **Edit** lets you rename,
move, replace or delete a favorite. When replacing filters, confirm with the
source item or search still open and unchanged. Closing or editing it cancels
that confirmation. A failed save keeps the editor or import preview open
for another attempt.

Choose **Folders** to browse or create a folder. **Save current filters**
saves into the selected folder. To move a favorite, choose **Edit**, then
**Change folder** and **Save**. Removing a folder keeps its searches in
**Unfiled**.

Favorites store the selection, filters and copied item text locally. See `poe2companion paths` for your directories.
Saving alone doesn't monitor listings. If an item or modifier is no longer available,
the search stops instead of dropping the filter.

### Live searches

Choose **Live** beside a saved item search to open the official trade site
in your default browser. Sign in there and activate live search if prompted.
Keep the live tab open; it can run in the background. Closing it stops
alerts. Enable the extension again on any reopened tab. Exchange searches
don't support Live.

For in-game notifications, load the optional **Market alerts** extension.
Its folder is `share/retinue/games/poe2/market-alerts` under the Retinue
install directory. With Homebrew, that directory is `$(brew --prefix retinue)/libexec`.
For a Flatpak browser, copy the extension folder to Downloads if it isn't visible.

1. In Edge or Chrome, open **Extensions**, enable **Developer mode**
   and choose **Load unpacked**. Select the **market-alerts** folder.
   In Firefox, use **This Firefox** → **Load Temporary Add-on** in
   `about:debugging` and select its `manifest.json` again after each restart.
2. In **Alt+M**, change **Alerts: off** to **Silent** or **Sound**, then choose **Live**.
3. Once the live results are ready, click the extension on that tab.
   **ON** means new listings will appear in game. Click again to stop.

The extension sends a search fingerprint and a count to the companion on
this computer. Your sign-in stays in the browser. Existing rows don't trigger
alerts. If you see **!**, check the alert setting and reopen the search from
Market. The companion remembers the 20 most recent live searches for this
session. A live reload restores them only for the same game process and
character. **F9 → Stop all live searches** forgets these searches and cancels
queued listing sounds. It doesn't mute trade whispers.

## Evaluate

![Evaluate overlay with item filters and an estimated value](images/poe2companion-evaluate.webp)

On KDE Wayland, hover an item and press **Alt+E**. Companion copies its item text,
opens the in-game **Evaluate** panel, and resolves searchable attributes using current trade
metadata. It selects your character's trade league when you switch characters;
manual choices persist between items. If detection is unavailable, it retains a
valid selection or uses the trade API's first league. Click modifiers to include them,
adjust their ranges, then select **Search** or press Enter outside a numeric field.
Crafting bases, identified uniques and categories outside equipment, jewels and
maps search automatically when trade rate usage is below 75%. For other items,
Evaluate can restore recent results when you reopen an item or change the
filters back. If the league, filters and sort order don't match a recent search,
the panel waits for **Search**. Editing a filter doesn't submit a new trade query.
League detection does not require an account login.

Evaluate and Market share the trade usage bar and retry countdown. Closing one
window won't reset the other. During a cooldown you can edit filters and
compare existing results. Additional pages wait for the latest retry time;
sorting loaded Exchange offers doesn't make a trade request.

The item and results scroll independently. Short items leave more space for
results. In a short window, expanded price details can also scroll. The panel fetches
asking-price listings in batches of ten. Scroll with the wheel
or drag the results scrollbar; approaching the end loads more.
Hover an equipment row to compare the listed item's stats with your own.
The preview follows the row under the pointer as you scroll.
Property values use the listing's colors when available. On the evaluated
item, **P** and **S** mark prefix and suffix tiers. Hover a selectable
modifier to see its copied roll range, separate from your search bounds.
Click **Price**, **Listed**, or an item-stat heading to sort the full trade search.
For mixed currencies in Evaluate or Market, hover a price to see its approximate
value in the most common currency shown. Price sorting compares loaded listings
only when all rates are available for the league. Otherwise it keeps the trade
site's order. The seller's asking price stays in its original currency.
Weapon listings show DPS; gem listings show level, sockets and quality. When
buyout and in-person listings appear together, hover the icon beside a price
to see the trade method.
Sorting keeps the previous rows visible until updated listings arrive. Recent
listing details can be reused within the same league; **Refresh** asks for fresh
prices. A failed update keeps the table and shows an error beside its count.
Rate-limit countdowns disable requests until they can resume.

The scales icon in the title bar opens **Market** without closing Evaluate.
Click the results heading to open the search on the trade website.
Search initially uses **Instant Buyout**. The gear opens that window's
search defaults. Evaluate and Market have separate **Buyout Price** and
**Status** settings. Evaluate also remembers **Listed**. Changes on a results
table apply to that search only. Switching profiles reapplies Evaluate
defaults; reopening a favorite uses its saved filters.

Unresolved modifiers remain readable without range controls;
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
properties, totals or modifier groups. Weapon DPS and defences use
quality-normalized values when the item is modifiable.

Evaluate combines compatible rolls into trade filters for attributes, life,
mana, resistances and movement speed. For example, 80 life and 20 strength
give **120 total maximum Life**. Use **Show Hidden Mods** to filter by an
individual roll instead. Selected filters stay visible when you collapse
the list. Selecting both a total and a roll requires both to match.
When the affixes are known, you can also filter by empty prefixes or suffixes.
A **Desecrated Prefix** or **Desecrated Suffix** occupies a slot. Look for
**Unrevealed** in the filters. If both kinds are present, **Show Hidden Mods**
reveals their separate counts.

### Evaluate Profiles

**Crafting Base** matches the base, item level and fixed modifiers;
**Exact Match** defaults for uniques and unmodifiable items. **Broad (-10%)** keeps
the selection and relaxes variable bounds. Switching profiles does not submit a
search or save a category preference. If the catalog cannot identify a roll,
Evaluate leaves it out of totals. Unranked supported filters remain selectable.

In **Settings → Evaluate profiles**, choose which profiles appear for each
item category, set a default or reorder the list. **Add profile** lets you
choose modifier types or keep the current selection and change its bounds.
For example, a minimum of **-15%** accepts 68 or more on a roll of 80.
Scroll over a percentage to adjust it, or hold Shift for steps of five.
**Any** leaves that end open. Fixed rolls don't widen.

**Save** applies the defaults to the next item. Saved Market searches keep
their own filters, even if you remove the profile.

### Panel Controls

Escape closes an open menu first, then the panel. The close button closes the
panel directly. Moving outside returns pointer and
keyboard input to the game without closing the panel or requiring a click.
Alt+Tab preserves the evaluation; returning restores it without grabbing keyboard
focus. Numeric fields support caret navigation, drag/Shift selection and
Ctrl+A/C/X/V. Focus selects the number; clicking again places the caret.
Tab/Shift+Tab moves between included bounds without selecting other filters.
Drag the title or empty title-bar space
to move it; only the league name opens the selector. Zoom is in **Settings**, in
5% steps. League, search status, scale and HUD settings persist between sessions.
Use `--no-overlay` for observation without desktop integration.

## Status and events

```bash
retinue poe2 status
retinue poe2 doctor
retinue poe2 session --watch
retinue poe2 events --watch
```

Omit `--watch` for a single read. With the game closed, `session` shows the
last observation, including its time and any read error. `events` shows up to
128 recent changes. The daemon saves these in a private local cache;
deleting the cache removes this history. A saved observation does not resume
XP tracking or select the league for a trade.

In JSON, a saved result has `"connected": false` and `"historical": true`.
An active watch reports a gap on disconnect instead of replaying old events.
A new watch can start with saved data and stays open until interrupted.
The [MCP server](mcp.md) offers the same observation and changes together
through `poe2_session` when started with `--player`. If the latest save
failed, the running daemon reports a storage error instead of presenting
an older observation as the latest.

An untested observer is not a successful read. See [health reporting](developer/health.md).

## Preview without a game

```bash
poe2companion preview list
poe2companion preview image armour-peers peers.png
poe2companion preview image listing-preview listing.png
```

These examples use fixture data; they submit no trade requests.
