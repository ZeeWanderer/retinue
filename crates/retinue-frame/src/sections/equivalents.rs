//! Optional direct-ink equivalents. The destination binds only finished
//! pixels; a producer never becomes a predecessor of that destination.
use super::*;
use lru::LruCache;
use retinue_render::work::SpareWork;
use std::{
    num::NonZeroUsize,
    sync::{
        Mutex, Weak,
        atomic::{AtomicBool, AtomicU64, Ordering::Relaxed},
    },
};

pub(super) struct Candidate {
    layer: usize,
    ink: Arc<CanvasInk>,
    origin: (i32, i32),
    bounds: Rect,
}
impl Candidate {
    pub fn declare(scene: &Sections) -> Arc<Vec<Self>> {
        let mut result = Vec::new();
        let mut base = 0;
        for (run, at) in scene.runs() {
            for (i, s) in run.layers.iter().enumerate() {
                if s.opacity == 255 && s.ink.sample_candidate() {
                    let origin = at.point(s.origin);
                    result.push(Self {
                        layer: base + i,
                        bounds: s.ink.coverage(origin, at.rect(s.clip)),
                        ink: s.ink.clone(),
                        origin,
                    });
                }
            }
            base += run.layers.len() + usize::from(run.special.is_some());
        }
        Arc::new(result)
    }
}
pub(super) struct Sample {
    pub layer: usize,
    pub bounds: Rect,
    pub image: Arc<RasterImage>,
}
struct Slot {
    ink: Weak<CanvasInk>,
    pending: AtomicBool,
    ready: OnceLock<Arc<RasterImage>>,
}
#[derive(Debug)]
struct Charge(Arc<AtomicU64>, u64);
impl Drop for Charge {
    fn drop(&mut self) {
        self.0.fetch_sub(self.1, Relaxed);
    }
}
struct Offer(Weak<Slot>);
impl Drop for Offer {
    fn drop(&mut self) {
        if let Some(slot) = self.0.upgrade() {
            slot.pending.store(false, Relaxed);
        }
    }
}
impl Offer {
    fn build(self, charge: Charge, shape: Rect, offset: (i32, i32), scope: &mut Parallelism) {
        let Some(ink) = self.0.upgrade().and_then(|s| s.ink.upgrade()) else {
            return;
        };
        let mut bits = vec![0; charge.1 as usize];
        let Ok(mut p) = Painter::hosted(&mut bits, shape.width, shape.height, scope) else {
            return;
        };
        ink.issue(&mut p, offset);
        if p.finish().is_err() {
            return;
        }
        if let Some(slot) = self.0.upgrade()
            && let Ok(image) =
                RasterImage::from_leased_bgra(bits, shape.width, shape.height, charge)
        {
            let _ = slot.ready.set(Arc::new(image));
        }
    }
}

type ApplicabilityKey = (usize, (i32, i32), u32, u32);
struct Binding {
    slot: Arc<Slot>,
    // Keep only the vector header after retirement, never the old scene's
    // entire inline candidate array through a weak slice.
    consumers: Vec<Weak<Vec<Candidate>>>,
}
impl Binding {
    fn select(&mut self, consumer: &Arc<Vec<Candidate>>) {
        if self
            .consumers
            .iter()
            .any(|c| std::ptr::addr_eq(c.as_ptr(), Arc::as_ptr(consumer)))
        {
            return;
        }
        self.consumers.retain(|c| c.strong_count() != 0);
        self.consumers.push(Arc::downgrade(consumer));
    }
}
struct Index {
    // Cold observations compete with each other, never with selected products.
    observed: LruCache<ApplicabilityKey, Weak<CanvasInk>>,
    bound: std::collections::HashMap<ApplicabilityKey, Binding>,
}
pub(super) struct Equivalents {
    index: Mutex<Index>,
    bytes: Arc<AtomicU64>,
    limit: u64,
}
impl Equivalents {
    pub fn charged_bytes(&self) -> u64 {
        self.bytes.load(Relaxed)
    }
    pub fn new(limit: u64, entries: NonZeroUsize) -> Self {
        Self {
            index: Mutex::new(Index {
                observed: LruCache::new(entries),
                bound: Default::default(),
            }),
            bytes: Default::default(),
            limit,
        }
    }
    pub fn select(
        &self,
        candidates: &Arc<Vec<Candidate>>,
        target: Rect,
        area: &Region,
        spare: &mut SpareWork,
    ) -> Vec<Sample> {
        if candidates.is_empty() || self.limit == 0 {
            return Vec::new();
        }
        let Ok(mut index) = self.index.try_lock() else {
            return Vec::new();
        };
        let mut selected = Vec::new();
        let mut reclaimed = false;
        for c in candidates.iter() {
            let b = target.intersection(c.bounds);
            if b.is_empty() || !area.intersects(b) {
                continue;
            }
            let bytes = bytes_for(b.width, b.height);
            if bytes > self.limit || bytes > isize::MAX as u64 {
                continue;
            }
            let offset = (
                i64::from(c.origin.0) - i64::from(b.x),
                i64::from(c.origin.1) - i64::from(b.y),
            );
            let (Ok(x), Ok(y)) = (i32::try_from(offset.0), i32::try_from(offset.1)) else {
                continue;
            };
            let key = (Arc::as_ptr(&c.ink) as usize, (x, y), b.width, b.height);
            let whole = || area.rects().iter().any(|r| r.intersection(b) == b);
            if let Some(binding) = index.bound.get_mut(&key) {
                if let Some(image) = binding.slot.ready.get().cloned() {
                    binding.select(candidates);
                    selected.push(Sample {
                        layer: c.layer,
                        bounds: b,
                        image,
                    });
                    continue;
                }
                if !spare.is_empty() || binding.slot.pending.load(Relaxed) || !whole() {
                    continue;
                }
            } else {
                if !whole() {
                    continue;
                }
                if index.observed.get(&key).is_none() {
                    index.observed.put(key, Arc::downgrade(&c.ink));
                    continue;
                }
                if !spare.is_empty() {
                    continue;
                }
            }
            let capacity = index.observed.cap().get();
            if (self.bytes.load(Relaxed) > self.limit - bytes || index.bound.len() >= capacity)
                && !reclaimed
            {
                index.bound.retain(|_, b| {
                    (b.slot.ready.get().is_some() || b.slot.pending.load(Relaxed))
                        && b.consumers.iter().any(|c| c.strong_count() != 0)
                });
                reclaimed = true;
            }
            // Selection is the sole reserving writer (under the index lock).
            // Release is tied to the native pixel owner, including queued blits.
            if self.bytes.load(Relaxed) > self.limit - bytes
                || (index.bound.len() >= capacity && !index.bound.contains_key(&key))
            {
                continue;
            }
            let binding = index.bound.entry(key).or_insert_with(|| Binding {
                slot: Arc::new(Slot {
                    ink: Arc::downgrade(&c.ink),
                    pending: false.into(),
                    ready: OnceLock::new(),
                }),
                consumers: Vec::new(),
            });
            binding.select(candidates);
            let slot = &binding.slot;
            slot.pending.store(true, Relaxed);
            let offer = Offer(Arc::downgrade(slot));
            self.bytes.fetch_add(bytes, Relaxed);
            let charge = Charge(self.bytes.clone(), bytes);
            spare.offer(move |scope| offer.build(charge, b, (x, y), scope));
        }
        selected
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::{
        Color, Command,
        work::{Executor, Limits},
    };
    #[test]
    fn repair_selects_by_local_crop_and_version_not_by_surface_position() {
        let clip = Rect {
            width: 52,
            height: 30,
            ..Default::default()
        };
        let ink = Arc::new(CanvasInk::prepare(
            &[Command::Polygon {
                points: vec![[-1.25, 0.5], [10.25, 1.5], [1.5, 8.25]],
                color: Color::rgba(25, 156, 210, 170),
            }],
            1.,
            &mut Default::default(),
        ));
        let local = |x| Sections::local_ink([(Key::new("ink", 0), ink.clone(), (x, 4), clip)]);
        let candidates = Candidate::declare(&local(5));
        // Pressure the one-entry binding directory while leaving enough pixel
        // budget for a retired, still-leased image and the new producer.
        let bank = Equivalents::new(4096, NonZeroUsize::MIN);
        let empty = Region::from(Rect {
            x: 45,
            width: 1,
            height: 1,
            ..Default::default()
        });
        let full = Region::from(clip);
        let mut g = SpareWork::default();
        assert!(bank.select(&candidates, clip, &empty, &mut g).is_empty());
        assert!(bank.select(&candidates, clip, &full, &mut g).is_empty());
        assert_eq!(bank.bytes.load(Relaxed), 0);
        assert!(bank.select(&candidates, clip, &full, &mut g).is_empty());
        assert!(bank.bytes.load(Relaxed) > 0);
        drop(g); // Cancelled before admission.
        assert_eq!(bank.bytes.load(Relaxed), 0);
        let pool = Executor::new(Limits {
            participants: 2.try_into().unwrap(),
            tasks: 8,
        });
        let mut g = SpareWork::default();
        assert!(bank.select(&candidates, clip, &full, &mut g).is_empty());
        pool.offer(std::mem::take(&mut g));
        let start = std::time::Instant::now();
        let moved = Candidate::declare(&local(21));
        let sample = loop {
            if let Some(sample) = bank.select(&moved, clip, &full, &mut g).pop() {
                break sample;
            }
            assert!(start.elapsed().as_secs() < 5);
            std::thread::yield_now();
        };
        let b = sample.bounds;
        assert_eq!(b.x, candidates[0].bounds.x + 16);
        let paint = |sample: Option<&Sample>| {
            let mut pixels = vec![0; 52 * 30 * 4];
            let mut p = Painter::new(&mut pixels, 52, 30).unwrap();
            p.fill_rounded_rect(0, 0, 52, 30, 0, [35, 75, 90, 255]);
            if let Some(s) = sample {
                p.draw_image(&s.image, b.x, b.y, b.width, b.height);
            } else {
                ink.issue(&mut p, (21, 4));
            }
            p.finish().unwrap();
            pixels
        };
        let direct = paint(None);
        assert!(direct.chunks_exact(4).any(|p| p != [35, 75, 90, 255]));
        assert!(
            direct
                .iter()
                .zip(paint(Some(&sample)))
                .all(|(a, b)| a.abs_diff(b) <= 1)
        );
        assert!(
            bank.select(&Candidate::declare(&local(0)), clip, &full, &mut g)
                .is_empty(),
            "cut at the left edge"
        );
        let version = Arc::new(CanvasInk::prepare(
            &[Command::Ring {
                center: (4., 4.),
                radius: 3.,
                thickness: 1.,
                color: Color::rgb(0xffffff),
            }],
            1.,
            &mut Default::default(),
        ));
        let changed = Sections::local_ink([(Key::new("ink", 0), version, (21, 4), clip)]);
        let changed = Candidate::declare(&changed);
        for _ in 0..3 {
            assert!(bank.select(&changed, clip, &full, &mut g).is_empty());
            assert!(
                g.is_empty(),
                "an unrelated observation cannot displace a live consumer"
            );
        }
        drop(candidates);
        assert_eq!(
            bank.select(&moved, clip, &full, &mut g).len(),
            1,
            "a translated consumer still owns the same selected product"
        );
        drop(moved);
        let outstanding = bank.charged_bytes();
        assert!(bank.select(&changed, clip, &full, &mut g).is_empty());
        assert!(
            !g.is_empty(),
            "last consumer retired; the new product can be admitted"
        );
        assert!(
            bank.charged_bytes() > outstanding,
            "eviction cannot release outstanding pixels"
        );
        drop(g);
        assert_eq!(bank.charged_bytes(), outstanding);
        drop(sample);
        assert_eq!(bank.charged_bytes(), 0);
    }
}
