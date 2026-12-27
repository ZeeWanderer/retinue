# Warframe Artwork

`platinum.png` and `ducats.png` are Warframe currency icons owned by Digital Extremes. These exact
copies come from AlecaFrame 2.6.90.

Their DE provenance can be checked independently:

- `platinum.png` is the [`PlatinumLarge.png`](https://wiki.warframe.com/w/File:PlatinumLarge.png)
  art published by the official WARFRAME Wiki.
- `ducats.png` is an older size of the current
  [PublicExport asset](https://content.warframe.com/PublicExport/Lotus/Interface/Icons/StoreIcons/Currency/Ducat.png!00_-49OhiZUiif4NhKrOS8EpA).
  `ExportManifest.json` maps
  `/Lotus/Types/Items/MiscItems/PrimeBucks` to
  `/Lotus/Interface/Icons/StoreIcons/Currency/Ducat.png`.

Shared fonts and their licenses live under [`assets/`](../../../assets/README.md).

`forma.png` is Digital Extremes' Forma art copied from AlecaFrame's public asset CDN. Aleca uses
this same custom image for relic rewards because WFCD relic data does not publish a Forma reward
image.

The live companion requests reward art through the daemon using Warframe
Market identities. The six [sample parts](../../../test/wfcompanion/fixtures/relic-parts)
from its static asset service are installed only for the offline reward
preview. They are not a fallback for missing or stale live data.

The Warframe icon files are not covered by this repository's Apache-2.0 license. Their use remains
subject to Digital Extremes' [Warframe Content Policy](https://www.warframe.com/en/contentpolicy),
including its non-commercial-use terms.
