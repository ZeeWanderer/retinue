# Desktop GUI

Run `wfgui` after [installing the service](installation.md).
To add the application and its icon to the desktop menu, use
`retinue warframe gui install`. Inspect or remove the launcher with
`retinue warframe gui status` or `retinue warframe gui uninstall`.
This does not remove your builds.

## Pages

- Foundry: equipment, ownership, components, favorites and crafting filters.
- Mastery Helper: progress and candidates from owned equipment, relics or platinum.
- Inventory: parts, sets, relics, mods and arcanes with prices and filters.
- Relic Planner: owned relics, reward search and refinement values.
- Market: account, listings and order management.
- Build Planner: equipment configurations, Overframe builds, groups and Forma plans.
- Settings: daemon status and image-cache controls.

The right rail shows timers/fissures or a market order book. Click a component to
view listings or its void badge to find relics. Right-click anywhere on a collection
card for item actions, or right-click a component for that part's actions.
If the service disconnects, Activity labels the last events as cached.
Expired missions still disappear. The rail requests fresh data on reconnect.

The title bar provides scaling and animated rail controls. In a floating window,
hover over an edge or corner to see which way it resizes. Collapsed navigation
keeps the player's mastery emblem; hover it for the full name and rank.
Choosing Foundry in the sidebar focuses its search field. Choosing Settings
focuses Refresh. Use Ctrl+F for page search and Escape to leave it. In Build Planner, Ctrl+F
selects the active equipment filter or Discover search, not the Market rail.

**Show in Relic Planner** on a relic opens its family and refinements.
On a part it shows the relics that drop it and highlights the matching rewards.

A refinement can show a platinum estimate while some rewards still lack
seller prices. The estimate includes only the known payouts at their original
odds. Comparing the return per trace against Radiant requires complete
prices for both refinements.
Favorites come first in Foundry and, optionally, in Relic Planner. Inventory
keeps your selected sort. A tab without that field shows Name in the same
direction until you return or choose a different sort. Mastery Helper keeps
its recommendation order.

**Show in Foundry** from Inventory highlights each matching ingredient in
a recipe. The Foundry vault filter applies only to Prime equipment with
known vault status, including when you choose **No**.

Foundry and Mastery Helper count owned weapons when a recipe requires them.
A recipe that uses two copies needs two distinct weapons. Material coverage
alone does not establish that the game will let you craft the item.

If the rail cannot verify a new order, check your orders before posting again.
Retrying the account read does not submit another order.

For items traded in lots, the order editor shows the quantity it will
list. For example, entering 7 with 3 per trade lists 6. A positive quantity
below one lot lists one lot. Hiding or showing an order preserves its
remaining quantity. Completing a trade requires an exact number of lots.

A click on a fissure opens the corresponding relic selection. The Activity bell has three positions:
Off, GUI (while a window is open), and On (persistent).
See [notifications](daemon.md#notifications) for control from a terminal.

Stars and zoom persist between launches. Foundry's Favorites filter includes
equipment with a starred ingredient. Mastery counts only the equipment's own
star, both in the filter and in the XP forecast.

`wfgui --scale 120` sets the starting zoom for one launch. If the window is
too small, the title bar shows the zoom that fits. Settings also shows your
preferred zoom, which returns when there is enough space.

Player-dependent views use the last saved inventory;
[launch the companion](companion.md) and enter the Orbiter if there is no profile.

## Image Storage

Open **Settings** to check disk usage or release render layers. Visible images
stay in memory while the window uses them.

- **Downloaded images** clears Warframe originals. Images shared with
  other games are kept. Missing originals download again when needed.
- **Thumbnails** clears resized copies on this computer, even when the
  daemon is offline. Retinue rebuilds them from the originals.

If the connection drops during cleanup, Retinue checks the size again
without repeating the deletion.

## Market Visibility

Choose a mode above your orders. **Online** and **In game** apply only
while the Warframe companion is connected to the game. **Automatic** sets
In game during that session. When you exit Warframe, Retinue withdraws
your status even if the GUI stays open. **Off (saved)** means the choice
is saved but inactive. A game launch can restore your saved choice without
opening the GUI. Retinue checks the signed-in account first.

If a saved session can't be verified, use **Retry** or **Sign out** to
remove the local session. Orders stay hidden until verification succeeds.
An expired session requires signing in again. Signing out in one window
clears the old orders and drafts in other windows too.

Older releases saved one visibility setting for all accounts. If your
current Market account has no setting, Retinue offers that previous choice
above your orders. You stay invisible until you choose a mode. **Keep
invisible** saves that choice and dismisses the offer. Existing account
settings take precedence.

## Mastery Helper

Purple shows earned XP toward the next rank. Gold shows how far you could
get by finishing your favorite equipment, including favorites hidden by a
filter. The bar stops at the next rank.

Game content counts equipment, Star Chart separates nodes and junctions
on both difficulties, and Intrinsics tracks Railjack and Duviri. In a
narrow window, select a heading to switch panels. A dash means the value
is unknown, not zero. If the Star Chart catalog is unavailable, Retinue
can still show observed completions without estimating rank XP.

Hover the platinum symbol by the rank bar to see how many visible prices
are refreshing. Price requests do not block progress updates.

## Equipment Copies

In Build Planner, open Equipment and select an item. Choose a copy, then
**Set baseline** to use its capacity and polarities. This also works on copies
with no saved configurations. **Add to group** saves a configuration as a build.
Refreshing inventory keeps the selected copy when it still exists.

## Shared Build Groups

Open Build Planner in two windows to work with the same saved groups. A change
in one updates the other. The planner keeps the selected build when it still
exists and clears calculations for a changed group.

Calculating a [Forma plan](forma-plan.md) also updates the other window.
It can reopen the result without running the calculation again. **Current**
shows the saved configuration; **Planned** shows the fitted slots for the
selected build. A new result from another window doesn't switch your view.

If someone edits your group while you are typing, your local draft stays visible
but cannot overwrite their changes. Cancel to review the updated group. When
adding a build you can also choose a different group.

Adding a changed configuration or Overframe build saves a new version
alongside the previous one. Adding the same loadout twice leaves the group
and its calculated plan unchanged. When names repeat, the list numbers
them in group order. Check that number in the confirmation when removing
an older version.

## Build Discovery

In Build Planner, choose Discover and select an item. Search filters by
title. Newest uses the creation date, while Updated uses the last edit.
Overframe sorts all matches before sending each page. Previous and Next
keep the submitted title until you run a new search.

Public searches need no sign-in. To see **My builds** or **My favorites**
across all equipment, choose **Account builds** on the Discover equipment
picker. To narrow either list to one item, select the item first.

Choose **Sign in to Overframe** and finish on Overframe's page. This opens a separate
window using the system's Python 3, PyGObject, GTK 4 and WebKitGTK 6.0.
Some identity providers may decline sign-in in an embedded browser.
Sign out removes Retinue's dedicated browser profile. It does not sign you
out of Warframe Market, change your regular browser or delete saved groups.

Select a build to preview its mods and notes. Opening it does not change
your groups. Use Add to group to save a local snapshot. Links to Overframe
appear below the original notes in both the preview and the saved build.
Opening one in your browser keeps your place in the planner.

## Captures

```bash
wfgui --preview foundry.png --size 1920x1080 --scale 120
wfgui --preview filters.png --page foundry:filters
wfgui --preview plan.png --page builds:plan
wfgui --live --preview builds.png --page builds:discover --select "Revenant Prime"
wfgui --preview pages --page all
```

Previews use sample data by default. Add `--live` to use service data;
inspect screenshots for identifying information before sharing them.
See [desktop implementation](developer/native-ui.md) and [workflows](developer/workflows.md).
