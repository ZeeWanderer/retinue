# Assets

Choose the source by lifetime. Client controls ship with the program. For
game items, request a known identity from the daemon, not a path on disk.
Both use the same [image sizing and filtering](ui-drawing.md#images-and-masks).

## Packaged artwork

Each client has an [icon catalog](../../cmake/Artwork.cmake). Use a name
such as `ui/nav_builds` without the extension. The loader decodes bitmaps
and turns flat-color SVG shapes into immutable paths once. Use solid fills
and strokes, not gradients, filters, dashed strokes or external references.
Only trusted application artwork goes through this parser.

Keep textures in their original format. For oversized bitmap sources used
only as small badges, the build generates a bounded rendition. The desktop
launcher gets the scalable SVG plus PNGs for fixed-size icon themes.

## Source and presentation

`src/daemon/assets.cpp` bounds concurrent acquisitions and coordinates
maintenance with outstanding work. Concurrent demand for the same resource
can share a fetch. A failed download must not publish incomplete bytes.

The [resource provider](../../src/session/artwork.cpp) shares a descriptor
read across views. The SDK combines a fixed frame or canvas destination
with layout zoom and display scale. The [session picture owner](../../src/session/pictures.cpp)
shares matching renditions by digest and pixel extent. It reads a verified
thumbnail where available and otherwise decodes and downsamples off the
presentation thread. Intrinsic and nearest-pixel requests use the source.

Moving a window between displays can keep the last pixels visible until a
new rendition arrives. Changing items releases the old request immediately.
The last mounted use releases demand. Submitted frames keep their own
references until rendering finishes.

## Missing images

A view should be able to lay out an empty image slot and accept later
versions without shifting adjacent controls. A new image in the same slot
changes ink; a different intrinsic size can matter if the layout depends
on it. See [drawing](ui-drawing.md) and [raster residency](render-residency.md).

[Artwork tests](../../test/daemon/artwork.py) exercise the service independently
of desktop presentation.
