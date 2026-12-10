use super::{Error, Glyph, GlyphRun, NativeFont, NonNull, PreparedFont, RetinueBlendPainter};
use crate::{Color, painter::Painter, resources::ResourceSize};
use std::ffi::c_void;

unsafe extern "C" {
    fn retinue_bl_outline_create(
        font: *const NativeFont,
        glyphs: *const Glyph,
        n: usize,
        bytes: *mut usize,
        result: *mut u32,
    ) -> *mut c_void;
    fn retinue_bl_outline_destroy(path: *mut c_void);
    fn retinue_bl_fill_outline(
        p: *mut RetinueBlendPainter,
        path: *const c_void,
        x: f64,
        y: f64,
        scale: f64,
        color: u32,
    ) -> u32;
}

pub(crate) struct Outline {
    path: NonNull<c_void>,
    pub(crate) run: GlyphRun,
    bytes: usize,
}
// Published BLPath is immutable. Queued fills retain the path implementation
// (or consume its geometry inline); no mutable path access crosses the bridge.
unsafe impl Send for Outline {}
unsafe impl Sync for Outline {}
impl Drop for Outline {
    fn drop(&mut self) {
        unsafe { retinue_bl_outline_destroy(self.path.as_ptr()) };
    }
}
impl ResourceSize for Outline {
    fn heap_bytes(&self) -> usize {
        self.bytes
    }
}
impl Outline {
    pub(crate) fn new(font: &PreparedFont, run: &GlyphRun) -> Result<Self, Error> {
        if font.identity != run.font().identity() || font.size != run.size() {
            return Err(Error::invalid("outline font"));
        }
        let (mut bytes, mut error) = (0, 0);
        let raw = unsafe {
            retinue_bl_outline_create(
                font.handle.as_ptr(),
                run.glyphs().as_ptr(),
                run.glyphs().len(),
                &mut bytes,
                &mut error,
            )
        };
        Ok(Self {
            path: NonNull::new(raw).ok_or_else(|| Error::blend2d("run outline", error))?,
            run: run.clone(),
            bytes,
        })
    }
    pub(crate) fn draw(&self, p: &mut Painter<'_>, origin: (f64, f64), scale: f64, color: Color) {
        let x = origin.0 + p.origin.0 as f64;
        let y = origin.1 + p.origin.1 as f64;
        let b = self.run.ink_bounds();
        let bounds = [
            x + f64::from(b.x) * scale - 1.,
            y + f64::from(b.y) * scale - 1.,
            x + f64::from(b.x + b.width) * scale + 1.,
            y + f64::from(b.y + b.height) * scale + 1.,
        ];
        if scale <= 0.
            || !bounds
                .into_iter()
                .chain([x / scale, y / scale])
                .all(f64::is_finite)
        {
            p.fail(Error::invalid("run outline transform"));
            return;
        }
        p.context.draw("run outline", Some(bounds), |raw| unsafe {
            retinue_bl_fill_outline(
                raw,
                self.path.as_ptr(),
                x,
                y,
                scale,
                u32::from_le_bytes(color.bgra()),
            )
        });
    }
}
