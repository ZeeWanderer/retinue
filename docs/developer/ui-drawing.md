# Text, images and drawing

[api:Text]: retinue::ui::Text
[api:Image]: retinue::ui::Image
[api:Canvas]: retinue::ui::Canvas
[api:GraphicsContext]: retinue::ui::GraphicsContext

Use a view hierarchy when the parts need separate layout, focus or actions.
Use a `Canvas` for a single illustration whose layers share measurements.
The two approaches can coexist: a button can have a drawn label.

## Text

Use `Text` when text participates in measurement. A label inherits its
font and foreground unless it supplies its own. A single line can shrink
to a minimum scale and truncate at a grapheme boundary. A multiline
label wraps when allowed. An editable field needs its full caret map, not
a cropped label.

`Text::multilineTextAlignment()` aligns each line within the measured label.
Stack alignment positions the entire label among its siblings.

`src/paint/text.cpp` shapes the run and resolves glyph placement.
`src/paint/blend.cpp` submits it. Keep glyph positioning and ink bounds
together: text that extends beyond a naive line box still needs damage.

## Images and masks

Pass a packaged asset, decoded pixels or a [provider resource](assets.md)
to `Image`. The view does not need a file extension, a pixel count or a cache.
An image uses its natural size by default. Use `resizable()` to stretch it to
its frame, or `scaledToFit()` to preserve its aspect ratio and center it.
Both reserve the proposed space while a download is pending.

```cpp
Image(item).placeholder(icon).scaledToFit().frame({.width = 72, .height = 72});
Image(pixelArt).resizable().interpolation(Interpolation::none)
    .frame({.width = 40, .height = 40});
```

The default bitmap filter is linear. Choose nearest pixels for pixel art.
Filtering is independent of layout: a vector uses its paths at the display
scale in either case. A mask affects the composed pixels, not the control's
input area.

```cpp
Rectangle{}.fill(tint).frame({.width = 19, .height = 19}).mask()
{
    Image(icon).scaledToFit();
}
```

Use the same modifier for a composite label. See [Activity rail](../../src/wfgui/rail/rail_p.view.cppm).
For custom drawings, `GraphicsContext::draw` accepts the same resources.
The provider overload returns false if there are no pixels to draw yet.

## Shapes

Use rectangles, rounded rectangles, circles and paths for simple geometry.
Compose the border and fill at the same logical size. Clipping a rectangular
stroke does not construct a rounded border. Draw operations belong to the
[local display list](render-pipeline.md#display-lists), not a context shared
with the host.

## Draw a measured illustration

For a label on a colored plate, let the text determine the height. Resolve
the label once, then draw that same result. The closure receives a
`GraphicsContext` and returns the size of the illustration in logical points.

```cpp
Canvas([](GraphicsContext& context) -> Size
{
    auto label = context.resolve("Primed Point Blank", {17}, 144,
        HorizontalAlignment::center);
    Size size{160, label.size.height + 12};
    context.fill({0, 0, size.width, size.height}, {0xff172030}, 6);
    context.draw(label, {(size.width - label.size.width) / 2, 6}, {0xffffffff});
    return size;
})
```

The returned bounds clip the drawing. Don't multiply them by the window
scale. To reveal part of an image, pass a clip to `GraphicsContext::draw()`
without changing the destination size. To let an illustration outgrow a
scrolling cell, present it in an overlay rather than drawing outside the cell.

The [Build Planner card](../../src/wfgui/builds/mod_card_p.view.cppm)
measures the title and effects before allocating artwork space. A long
description extends the body between the fixed frame ends. The
[hover presentation](../../src/wfgui/builds/card_overlay_p.view.cppm)
owns the animation and the slot anchor. Moving that recording alone doesn't
run the drawing closure again or require a separate image cache.
