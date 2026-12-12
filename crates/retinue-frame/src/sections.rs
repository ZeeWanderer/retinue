//! Semantically required group isolation is not an optional raster cache.
//! Resolve the last displayed ink for exits, then finish translucent group
//! producers before lending the same native lanes to the destination.
use crate::source::{Changes, Placed};
use retinue_render::damage::{Damage, Region};
use retinue_render::{
    Key, Rect,
    ink::{canvas::CanvasInk, text::FontBindings},
    painter::{Painter, PainterError, RasterImage},
    work::Parallelism,
};
use std::sync::{Arc, OnceLock};
mod advice;
mod equivalents;
mod issue;
mod mounts;
mod products;
#[cfg(test)]
mod tests;
mod viewport;
mod visibility;
pub use advice::{Advice, Selection};
pub use issue::{Target, TargetInk};
pub use mounts::Mount;
use mounts::{Position, Special};
pub use products::{IsolationProducts, SurfaceProducts};
use products::{Products, Request};
pub use viewport::Viewport;

/// A local paint source in painter order. A departure borrows its previously
/// displayed ink instead of asking an unmounted view to produce new commands.
pub struct LocalSection<'a> {
    pub key: Key,
    pub origin: (i32, i32),
    pub clip: Rect,
    pub opacity: u8,
    pub ink: Option<&'a [retinue_render::Command]>,
}

pub trait SectionSource {
    fn visit_sections(&self, visit: impl FnMut(LocalSection<'_>));
}

#[cfg_attr(feature = "test-control", derive(Clone))]
struct Section {
    key: Key,
    ink: Arc<CanvasInk>,
    origin: (i32, i32),
    clip: Rect,
    opacity: u8,
}
impl Section {
    fn isolated(&self) -> bool {
        self.opacity != 0 && (self.opacity != 255 || self.ink.isolated_effect())
    }
    // Only expand a cut to its full local source for a small, standalone
    // effect. A sliver of a panel must not allocate a panel-sized scratch.
    fn full_effect(ink: &CanvasInk) -> Option<Rect> {
        const MAX_LOCAL_PIXELS: u64 = 256 * 256;
        let b = ink.bounds();
        (ink.isolated_effect()
            && b.x == 0
            && b.y == 0
            && u64::from(b.width) * u64::from(b.height) <= MAX_LOCAL_PIXELS)
            .then_some(Rect {
                width: b.width,
                height: b.height,
                ..Default::default()
            })
    }
    fn local_crop(&self, b: Rect) -> (i64, i64, u32, u32) {
        (
            i64::from(b.x) - i64::from(self.origin.0),
            i64::from(b.y) - i64::from(self.origin.1),
            b.width,
            b.height,
        )
    }
}
fn bytes_for(w: u32, h: u32) -> u64 {
    (u64::from(w) * u64::from(h)).saturating_mul(4)
}
fn keep_larger(current: &mut Rect, r: Rect) {
    if u64::from(r.width) * u64::from(r.height)
        > u64::from(current.width) * u64::from(current.height)
    {
        *current = r;
    }
}
#[derive(Default)]
pub struct Sections {
    // A proof, not damage. One winning write bounds the initial load
    // to at most four disjoint rectangles, independent of scene size.
    overwrite: Rect,
    viewports: Vec<Viewport>,
    layers: Vec<Section>,
    isolates: Vec<usize>,
    mounts: Vec<Mount>,
    special: Option<Special>,
    visibility: OnceLock<Box<[visibility::Edit]>>,
    physical: OnceLock<issue::Declaration>,
    equivalents: OnceLock<Arc<Vec<equivalents::Candidate>>>,
}
#[derive(Default, Debug, Clone, Copy)]
pub struct IssueStats {
    pub isolated: usize,
    pub scratch_pixels: u64,
    pub ready: usize,
    pub cleared_pixels: u64,
}
/// Experimental control: replay the same operations with either owner of
/// the admitted lanes. The native-owned variant is not a production policy.
pub enum IssueExecutor<'a> {
    Cooperative(&'a mut Parallelism),
    NativeControl(std::num::NonZeroU32),
}
impl IssueExecutor<'_> {
    fn begin<'a>(
        &'a mut self,
        bits: &'a mut [u8],
        size: (u32, u32),
    ) -> Result<Painter<'a>, PainterError> {
        match self {
            Self::Cooperative(workers) => Painter::hosted(bits, size.0, size.1, workers),
            Self::NativeControl(lanes) => Painter::with_threads(bits, size.0, size.1, *lanes),
        }
    }
}
impl Sections {
    /// All resources must already be bound. An inline leaf cannot initiate
    /// another native pass or request an image from another producer.
    pub fn native(
        bounds: Rect,
        paint: impl Fn(&mut Painter<'_>) -> Result<(), PainterError> + Send + Sync + 'static,
    ) -> Self {
        Self {
            special: Some(Special::Native(bounds, Box::new(paint))),
            ..Default::default()
        }
    }
    pub fn group(program: Arc<Self>, bounds: Rect, opacity: u8) -> Arc<Self> {
        if opacity == 0 || bounds.is_empty() {
            return Arc::default();
        }
        if opacity == 255 {
            return Arc::new(Self::compose([Mount::new(program, (0, 0), bounds)]));
        }
        Arc::new(Self {
            special: Some(Special::Group(bounds, program, opacity)),
            ..Default::default()
        })
    }
    pub fn local_ink(
        layers: impl IntoIterator<Item = (Key, Arc<CanvasInk>, (i32, i32), Rect)>,
    ) -> Self {
        Self::from_layers(
            layers
                .into_iter()
                .map(|(key, ink, origin, clip)| Section {
                    key,
                    ink,
                    origin,
                    clip,
                    opacity: 255,
                })
                .collect(),
        )
    }
    fn from_layers(layers: Vec<Section>) -> Self {
        let mut isolates = Vec::new();
        let mut overwrite = Rect::default();
        for (i, s) in layers.iter().enumerate() {
            if s.isolated() {
                isolates.push(i);
            } else if s.opacity == 255
                && let Some(r) = s.ink.overwrite(s.origin, s.clip)
            {
                keep_larger(&mut overwrite, r);
            }
        }
        Self {
            overwrite,
            layers,
            isolates,
            ..Default::default()
        }
    }
    pub fn resolve(
        drawing: impl SectionSource,
        displayed: Option<&Self>,
        fonts: &mut FontBindings,
    ) -> Self {
        fonts.reclaim();
        let mut sections = vec![];
        drawing.visit_sections(|s| {
            let old = displayed.and_then(|p| {
                p.layers
                    .get(sections.len())
                    .filter(|l| l.key == s.key)
                    .or_else(|| p.layers.iter().find(|l| l.key == s.key))
            });
            let ink = match s.ink {
                Some(ops) => CanvasInk::resolve(old.map(|l| &l.ink), ops, 1., fonts),
                None => match old {
                    Some(old) => old.ink.clone(),
                    None => return,
                },
            };
            sections.push(Section {
                key: s.key,
                ink,
                origin: s.origin,
                clip: s.clip,
                opacity: s.opacity,
            });
        });
        Self::from_layers(sections)
    }
    fn placed(s: &Section, at: Position) -> Placed<'_, CanvasInk> {
        let origin = at.point(s.origin);
        let clip = at.rect(s.clip);
        // Group isolation is cropped to these bounds by the full replay path.
        let coverage = if s.isolated() {
            s.ink.bounds().visible(origin, clip)
        } else {
            s.ink.coverage(origin, clip)
        };
        Placed {
            product: &s.ink,
            origin,
            coverage,
            opacity: s.opacity,
        }
    }
    /// Select and reorder flat authored sections for isolated-ink and painter-order captures.
    #[cfg(feature = "test-control")]
    pub fn select_local(&self, order: impl IntoIterator<Item = usize>) -> Self {
        assert!(self.mounts.is_empty() && self.special.is_none() && self.viewports.is_empty());
        Self::from_layers(order.into_iter().map(|i| self.layers[i].clone()).collect())
    }
    pub fn sources(&self) -> impl Iterator<Item = (Key, Placed<'_, CanvasInk>)> + '_ {
        self.runs()
            .flat_map(|(run, at)| run.layers.iter().map(move |s| (s.key, Self::placed(s, at))))
    }
    pub fn changes(&self, next: &Self) -> Damage {
        if !self.mounts.is_empty() || !next.mounts.is_empty() {
            return self.mounted_changes(next);
        }
        let mut changed = Changes::default();
        if self.special.is_some() || next.special.is_some() {
            if !std::ptr::eq(self, next) {
                self.add_coverage(Position::ROOT, &mut changed);
                next.add_coverage(Position::ROOT, &mut changed);
            }
            return changed.finish();
        }
        for i in 0..self.layers.len().max(next.layers.len()) {
            let (old, new) = (self.layers.get(i), next.layers.get(i));
            if let Some((a, b)) = old.zip(new)
                && a.opacity == b.opacity
                && a.origin == b.origin
                && a.clip == b.clip
            {
                if a.opacity == 0 || Arc::ptr_eq(&a.ink, &b.ink) {
                    continue;
                }
                if a.opacity == 255 {
                    a.ink
                        .changed_ink(&b.ink, a.origin, a.clip, |r| changed.include(r));
                    continue;
                }
            }
            if let Some((a, b)) = old.zip(new)
                && a.opacity == 255
                && b.opacity == 255
                && let Some(c) = a.ink.rectangular_fill()
                && b.ink.rectangular_fill() == Some(c)
            {
                let a = Self::placed(a, Position::ROOT).coverage;
                let b = Self::placed(b, Position::ROOT).coverage;
                for r in a.outside(b).chain(b.outside(a)) {
                    changed.include(r);
                }
                continue;
            }
            for s in old.into_iter().chain(new) {
                if s.opacity != 0 {
                    changed.include(Self::placed(s, Position::ROOT).coverage);
                }
            }
        }
        changed.finish()
    }
    pub fn draw(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        workers: &mut Parallelism,
    ) -> Result<(), PainterError> {
        self.issue(pixels, size, workers, &Selection::default())
            .map(|_| ())
    }
    pub fn issue(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        workers: &mut Parallelism,
        selection: &Selection,
    ) -> Result<IssueStats, PainterError> {
        self.issue_target(pixels, size, workers, selection, None)
    }
    pub fn issue_target(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        workers: &mut Parallelism,
        selection: &Selection,
        repair: Option<&Region>,
    ) -> Result<IssueStats, PainterError> {
        self.issue_on(
            pixels,
            size,
            IssueExecutor::Cooperative(workers),
            selection,
            repair,
        )
    }
    pub fn issue_on(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        executor: IssueExecutor<'_>,
        selection: &Selection,
        repair: Option<&Region>,
    ) -> Result<IssueStats, PainterError> {
        self.prepare_target(size, selection, repair)(pixels, executor)
    }
    /// Resolve reads without touching a target or admitting native lanes.
    /// The returned issue owns its selected images until native completion.
    pub fn prepare_target<'a>(
        &'a self,
        size: (u32, u32),
        selection: &'a Selection,
        repair: Option<&Region>,
    ) -> impl FnOnce(&mut [u8], IssueExecutor<'_>) -> Result<IssueStats, PainterError> + 'a {
        self.physical
            .get_or_init(|| issue::Declaration::new(self))
            .prepare(self, size, selection, repair)
    }
    pub fn issue_indexed(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        executor: IssueExecutor<'_>,
        products: &mut IsolationProducts,
        repair: Option<&Region>,
    ) -> Result<IssueStats, PainterError> {
        self.physical
            .get_or_init(|| issue::Declaration::new(self))
            .prepare(self, size, products, repair)(pixels, executor)
    }
}
