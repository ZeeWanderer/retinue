# Warframe Companion

`wfcompanion` observes local Warframe state, publishes player data to `retinue-daemon`, and renders
Wayland overlays for relic rewards, relic selection and ducat-kiosk tooltips.

## Overlays

Relic rewards show Market prices and collection progress:

![Relic reward overlay](images/wfcompanion-relic-rewards.webp)

Relic selection ranks owned relics with complete prices first. While quotes
arrive, partial estimates use known prices and count unknown drops as zero.
An unpriced relic has no platinum estimate.

![Owned relic recommendations](images/wfcompanion-relic-suggestions.webp)

The ducat kiosk adds platinum prices and collection badges to item tooltips:

![Ducat-kiosk price and collection badges](images/wfcompanion-ducat-kiosk.webp)

## Launch

Follow [installation and Steam setup](installation.md). Use
`wfcompanion launch -- %command%` to start observing before login. For an
already running game, `wfcompanion` attaches without launching a second game;
`wfcompanion probe` reports detection. Use `--no-overlay` to collect without panels.

## Interaction

Press `Ctrl+Tab` while a relic overlay is visible to toggle interaction mode. KDE may request
global-shortcut permission on first use.

Interaction mode captures pointer input over the overlay. Press `Ctrl+Tab` again, click outside,
close the scene, or leave Warframe focus to return input to the game. Passive overlays remain
click-through.

## Relic Data

Warframe debug output triggers each relic scene. Relic selection and reward names use bounded
Scaleform state first. OCR captures after the stabilization deadline only when memory extraction
fails. The daemon resolves items, player state, assets, reward tables, and batched Market prices.

Reward cards show platinum, ducats, vault and ownership state, set components, and set value.
**Crafted** includes mastered equipment you no longer own and recipes in progress.
A reward label that could mean two different parts stays unpriced.
Selection cards rank owned relics using reward tables and current Market data.

## Ducat Kiosk

Hover a prime part to show its lowest platinum sell listing beside the native
ducat value. Component tooltips also show owned, mastered and subsumed glyphs for
the completed parent item, even when the part has no Market listing. Prices warm in the background
while the kiosk is open. Cached prices appear immediately, including older quotes,
while stale prices refresh in the background.
No listing means no platinum label; a failed request without a previous price shows
`--`. Listings are asking prices, not guaranteed proceeds.

The reader currently recognizes English kiosk titles and item names. Placement
requires the game viewport to match the overlay output; mismatched window sizes
hide the extra row. `retinue warframe doctor` reports kiosk, tooltip and pricing checks.

## Diagnostics

```bash
retinue warframe status
retinue warframe doctor
retinue warframe incidents
wfcompanion logs
```

First check the service and session. Then open the relevant screen and repeat
the check. A price lookup, the tooltip reader and the visibility of the plaque
are separate observations. See [health reporting](developer/health.md).

## Previews

```bash
wfcompanion preview list
wfcompanion preview image relic-suggestions selection.png
wfcompanion preview image ducat-tooltip kiosk.png
```

These images exercise presentation without the game. They do not verify live
detection, keyboard focus or provider availability.

To inspect a saved screenshot with the current daemon data, use
`wfcompanion preview replay rewards.jpg` or
`wfcompanion preview replay --selection selection.jpg`. The screenshot opens
in a separate window. Ctrl+Tab toggles interaction inside the window; Escape
closes it. Replay does not attach to a game.

## Player dataset

Enter the Orbiter with the companion running. Check for a saved profile with
`retinue warframe player 'type:player_profile' --fields player_level,live`.
A saved profile is available after the game exits. See [player queries](query.md#player-records)
for the full record types and [desktop app](gui.md) for inventory views.
