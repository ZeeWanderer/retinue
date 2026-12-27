# Shared Assets

The [artwork build](../cmake/Artwork.cmake) installs only the sources selected
for each client. Keep original textures here, not hand-generated size variants.
The desktop launcher uses the scalable [application icon](wfgui/app/wfgui.svg)
and generates its hicolor PNGs at build time. See [asset ownership](../docs/developer/assets.md)
for the distinction between installed icons and downloaded items.

The desktop Market icons, panel controls, settings, chevron and Builds glyph
use [Lucide](https://lucide.dev/) geometry ([license](wfgui/Lucide-LICENSE.txt)).
The zoom controls use [SVG Repo icon 163608](https://www.svgrepo.com/svg/163608/zoom-in)
and a matching minus variant ([license](wfgui/SVG-Repo-LICENSE.txt)).

`warframe/ui/` contains status glyphs shared by the Warframe GUI and companion.
See the [Warframe](warframe/overlay/README.md) and [PoE2](poe2/overlay/README.md)
asset notes for game-specific sources.

`fonts/roboto/Roboto-{Light,Regular,Medium,Bold}.ttf` are Roboto v2.137, matching
AlecaFrame's embedded family. Source: [Google Fonts archive revision](https://github.com/google/fonts/tree/724bf98e9f5cb98a1d3d5044f45a2e286b817401/apache/roboto).
`fonts/roboto/Roboto-LICENSE.txt` contains its Apache 2.0 license.
