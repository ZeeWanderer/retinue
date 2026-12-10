//! Experimental sampled representation of one shaped run at one device phase.
use super::super::{
    NativeImage, retinue_bl_fill_a8_mask, retinue_bl_image_create, retinue_bl_image_destroy,
};
use super::{Glyph, GlyphRun, NativeFont, NonNull, PreparedFont};
use crate::{Color, painter::Painter};
use std::{
    ffi::c_void,
    sync::{
        Arc, OnceLock, Weak,
        atomic::{AtomicBool, AtomicUsize, Ordering},
        mpsc::SyncSender,
    },
};

unsafe extern "C" {
    fn retinue_bl_sample_glyph_run(
        pixels: *mut u8,
        width: i32,
        height: i32,
        font: *const NativeFont,
        glyphs: *const Glyph,
        count: usize,
        x: f64,
        y: f64,
        scale: f64,
    ) -> u32;
}

pub(crate) struct Budget {
    limit: usize,
    bytes: AtomicUsize,
    builds: AtomicUsize,
    pub(crate) offers: Option<SyncSender<Offer>>,
}
impl Budget {
    pub(crate) fn new(limit: usize) -> Self {
        Self {
            limit,
            bytes: 0.into(),
            builds: 0.into(),
            offers: None,
        }
    }
    pub(crate) fn stats(&self) -> (usize, usize) {
        (
            self.bytes.load(Ordering::Relaxed),
            self.builds.load(Ordering::Relaxed),
        )
    }
}
struct Charge(Arc<Budget>, usize);
impl Charge {
    fn reserve(b: &Arc<Budget>, n: usize) -> Option<Self> {
        let mut used = b.bytes.load(Ordering::Relaxed);
        loop {
            let next = used.checked_add(n).filter(|v| *v <= b.limit)?;
            match b
                .bytes
                .compare_exchange_weak(used, next, Ordering::Relaxed, Ordering::Relaxed)
            {
                Ok(_) => return Some(Self(b.clone(), n)),
                Err(current) => used = current,
            }
        }
    }
}
impl Drop for Charge {
    fn drop(&mut self) {
        self.0.bytes.fetch_sub(self.1, Ordering::Relaxed);
    }
}
struct Coverage {
    _pixels: Vec<u8>,
    _charge: Charge,
}
unsafe extern "C" fn release(_: *mut c_void, _: *mut c_void, data: *mut c_void) {
    drop(unsafe { Box::from_raw(data.cast::<Coverage>()) });
}
struct Sample {
    image: NonNull<NativeImage>,
    scale: f64,
    phase: [f64; 2],
    crop: [i32; 4],
}
// Only the read-only image escapes construction; the native queued fill
// retains its storage and budget charge independently of this Rust handle.
unsafe impl Send for Sample {}
unsafe impl Sync for Sample {}
impl Drop for Sample {
    fn drop(&mut self) {
        unsafe { retinue_bl_image_destroy(self.image.as_ptr()) }
    }
}
pub(crate) struct Slot {
    pub(crate) run: GlyphRun,
    budget: Arc<Budget>,
    ready: OnceLock<Sample>,
    building: AtomicBool,
}
pub(crate) struct Offer {
    slot: Weak<Slot>,
    font: Weak<PreparedFont>,
    scale: f64,
    phase: [f64; 2],
    crop: [i32; 4],
}
impl Drop for Offer {
    fn drop(&mut self) {
        if let Some(s) = self.slot.upgrade() {
            s.building.store(false, Ordering::Release);
        }
    }
}
impl crate::ink::optional::Opportunity for Offer {
    fn produce(self) {
        let Some((run, budget)) = self
            .slot
            .upgrade()
            .map(|s| (s.run.clone(), s.budget.clone()))
        else {
            return;
        };
        let Some(font) = self.font.upgrade() else {
            return;
        };
        // Only native inputs are leased during construction. Do not keep a
        // retired consumer alive just to publish into its empty slot.
        if let Some(sample) = Slot::prepare(&run, &budget, &font, self.scale, self.phase, self.crop)
            && let Some(slot) = self.slot.upgrade()
        {
            let _ = slot.ready.set(sample);
        }
    }
}
impl Slot {
    pub(crate) fn new(run: GlyphRun, budget: Arc<Budget>) -> Self {
        Self {
            run,
            budget,
            ready: OnceLock::new(),
            building: false.into(),
        }
    }
    pub(crate) fn draw(
        self: &Arc<Self>,
        p: &mut Painter<'_>,
        font: &Arc<PreparedFont>,
        origin: (f64, f64),
        scale: f64,
        color: Color,
    ) -> bool {
        let x = origin.0 + p.origin.0 as f64;
        let y = origin.1 + p.origin.1 as f64;
        if ![x, y].iter().all(|v| v.abs() <= i32::MAX as f64) || !scale.is_finite() || scale <= 0. {
            return false;
        }
        let (tx, ty) = (x.floor(), y.floor());
        let phase = [x - tx, y - ty];
        let sample = match self.ready.get() {
            Some(s) if s.scale == scale && s.phase == phase => s,
            Some(_) => return false,
            None => {
                let ink = self.run.ink_bounds();
                let axis = |a: f32, extent: f32, phase: f64| {
                    let lo = (f64::from(a) * scale + phase).floor() - 1.;
                    let hi = ((f64::from(a) + f64::from(extent)) * scale + phase).ceil() + 1.;
                    (extent > 0.
                        && lo >= i32::MIN as f64
                        && hi <= i32::MAX as f64
                        && hi - lo <= 8192.)
                        .then_some((lo as i32, hi as i32))
                };
                let (Some((l, r)), Some((t, b))) = (
                    axis(ink.x, ink.width, phase[0]),
                    axis(ink.y, ink.height, phase[1]),
                ) else {
                    return false;
                };
                if !p.context.intersects([
                    tx as i64 + i64::from(l),
                    ty as i64 + i64::from(t),
                    tx as i64 + i64::from(r),
                    ty as i64 + i64::from(b),
                ]) {
                    return true;
                }
                // Bound one nonpreemptible optional build. Larger runs are
                // still correct via direct drawing; the eager control is unchanged.
                if self.budget.offers.is_some() {
                    let n = (r - l) as usize * (b - t) as usize;
                    // Advisory only. Charge::reserve arbitrates actual builds.
                    let available = self.budget.limit - self.budget.bytes.load(Ordering::Relaxed);
                    if self.run.glyphs().len() > 256 || n > available.min(64 * 1024) {
                        return false;
                    }
                }
                if self
                    .building
                    .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
                    .is_err()
                {
                    return false;
                }
                if self.ready.get().is_none() {
                    if let Some(tx) = &self.budget.offers {
                        let _ = tx.try_send(Offer {
                            slot: Arc::downgrade(self),
                            font: Arc::downgrade(font),
                            scale,
                            phase,
                            crop: [l, t, r, b],
                        });
                        return false;
                    }
                    if let Some(s) =
                        Self::prepare(&self.run, &self.budget, font, scale, phase, [l, t, r, b])
                    {
                        let _ = self.ready.set(s);
                    }
                }
                self.building.store(false, Ordering::Release);
                let Some(s) = self
                    .ready
                    .get()
                    .filter(|s| s.scale == scale && s.phase == phase)
                else {
                    return false;
                };
                s
            }
        };
        let [l, t, r, b] = sample.crop;
        let (Ok(dx), Ok(dy)) = (
            i32::try_from(tx as i64 + i64::from(l)),
            i32::try_from(ty as i64 + i64::from(t)),
        ) else {
            return false;
        };
        p.context.draw(
            "sampled glyph run",
            Some([dx as f64, dy as f64, tx + f64::from(r), ty + f64::from(b)]),
            |raw| unsafe {
                retinue_bl_fill_a8_mask(
                    raw,
                    sample.image.as_ptr(),
                    dx,
                    dy,
                    u32::from_le_bytes(color.bgra()),
                )
            },
        );
        true
    }
    fn prepare(
        run: &GlyphRun,
        budget: &Arc<Budget>,
        font: &PreparedFont,
        scale: f64,
        phase: [f64; 2],
        crop: [i32; 4],
    ) -> Option<Sample> {
        let [l, t, r, b] = crop;
        let (w, h) = (r - l, b - t);
        let n = (w as usize).checked_mul(h as usize)?;
        let charge = Charge::reserve(budget, n)?;
        let mut pixels = Vec::new();
        pixels.try_reserve_exact(n).ok()?;
        pixels.resize(n, 0);
        let result = unsafe {
            retinue_bl_sample_glyph_run(
                pixels.as_mut_ptr(),
                w,
                h,
                font.handle.as_ptr(),
                run.glyphs().as_ptr(),
                run.glyphs().len(),
                phase[0] - f64::from(l),
                phase[1] - f64::from(t),
                scale,
            )
        };
        if result != 0 {
            return None;
        }
        let ptr = pixels.as_mut_ptr();
        let owner = Box::into_raw(Box::new(Coverage {
            _pixels: pixels,
            _charge: charge,
        }));
        let mut error = 0;
        let raw = unsafe {
            retinue_bl_image_create(
                ptr,
                w,
                h,
                w as isize,
                1,
                Some(release),
                owner.cast(),
                &mut error,
            )
        };
        let Some(image) = NonNull::new(raw) else {
            drop(unsafe { Box::from_raw(owner) });
            return None;
        };
        budget.builds.fetch_add(1, Ordering::Relaxed);
        Some(Sample {
            image,
            scale,
            phase,
            crop,
        })
    }
}
