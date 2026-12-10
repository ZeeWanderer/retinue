# Render Residency

A surface owns a [product bank](../../crates/retinue-frame/src/sections/products.rs), independent of the executor and of the number of pages mounted in the window. It retains two kinds of pixels:

- A compositing operation may **require** an intermediate image, for example when a group fades as one object. A miss creates a producer that the destination must wait for. If the image does not fit the retention budget it still renders for this frame.
- An [optional equivalent](../../crates/retinue-frame/src/sections/equivalents.rs) can replace repeated drawing. Until a compatible image is ready, the frame draws its recorded commands. Optional preparation is not a dependency of the destination.

A moving or partially repaired view uses local crop and version information; an image for another version is not a substitute. Relocating pixels in an acquired backing is a separate choice; see [buffer repair](render-relocate.md).

The GUI's rendered-image setting replaces its surface bank. An in-flight frame can finish against its previous generation without writing into the new one. The byte counter includes retained isolation images and charged optional pixels, not all native temporaries, font data, or process RSS. Downloaded assets and resized source thumbnails are accounted separately.

See the [frame pipeline](render-pipeline.md) for scheduling, damage and presentation.
