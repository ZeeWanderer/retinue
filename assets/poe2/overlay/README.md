# Overlay Assets

Lato uses Regular, Semibold and Bold under the adjacent SIL Open Font License.
Regular/Bold come from Google Fonts (`ofl/lato`). Semibold is Lato 2.010,
decoded from the reference's WOFF to TrueType under the same license; it matches
the table's 600 weight and font version.

Item text uses the bundled Fontin SmallCaps by Jos Buivenga. The companion
ships it alongside the executable; no system font installation or download is needed.
See the [Fontin notice](Fontin-NOTICE.txt).

`frames/` contains item-header plaques, separators, window glyphs and search-button
ornaments and profile radios. Caps keep their aspect ratio; plaque centers repeat horizontally.
Search ornaments, profile radios, refresh, search errors and estimate glyphs
remain vector artwork. The build resolves `currentColor` in the SVG sources:
`#766D4E` for idle search, `#9F9D8A` for an unchecked radio and `#FFE3C7`
for highlighted search or checked radio.
Refresh uses the reference's Material UI Refresh glyph (MIT license).
The estimate help glyph uses the reference SVG in a 12px frame. The approximation
symbol uses the Liberation Sans Bold outline at 16px, matching the reference
browser's fallback for the missing Lato glyph.
Liberation Sans is copyright Google (2010) and Red Hat (2012), licensed under
SIL OFL 1.1 (the license text is in `Lato-OFL.txt`).

The current reference set comes from PoE Overlay II 1.68.0. Its relationship to
the original game assets and the applicable redistribution terms remain to be
verified. These third-party images are not covered by Retinue's Apache license.
