//! Compile each pass's direct reads after repair. Immediate sharing is paid
//! for by this pass alone; predicted future use may only consume spare work.
use super::*;
use retinue_render::work::SpareWork;
use std::{
    num::NonZeroUsize,
    sync::{
        Mutex, Weak,
        atomic::{
            AtomicBool, AtomicU64,
            Ordering::{Acquire, Relaxed, Release},
        },
    },
};

// Admission units are relative, not measured nanoseconds. Charge a full
// source read even when a sparse recording has very little actual ink.
const PIXELS_PER_REPLAY_UNIT: u64 = 4096;
const SHARED_BUILD_UNITS: usize = 16;

pub(super) struct Candidate {
    layer: usize,
    ink: Arc<CanvasInk>,
    origin: (i32, i32),
    bounds: Rect,
}
impl Candidate {
    pub fn declare(scene: &Sections) -> Arc<Vec<Self>> {
        let mut result = Vec::new();
        let mut visibility = scene.visibility();
        let mut base = 0;
        for (run, at) in scene.runs() {
            for (i, s) in run.layers.iter().enumerate() {
                if s.opacity == 255 && s.ink.sample_candidate() {
                    let clip = visibility.clip(base + i, at.rect(s.clip));
                    if clip.is_empty() {
                        continue;
                    }
                    let origin = at.point(s.origin);
                    result.push(Self {
                        layer: base + i,
                        bounds: s.ink.coverage(origin, clip),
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
    #[cfg(feature = "product-census")]
    sampled: AtomicBool,
    #[cfg(feature = "product-census")]
    census: Arc<Census>,
}
impl Slot {
    fn import(&self, layer: usize, bounds: Rect) -> Option<Sample> {
        let image = self.ready.get()?.clone();
        #[cfg(feature = "product-census")]
        {
            self.census.draws.fetch_add(1, Relaxed);
            if !self.sampled.swap(true, Relaxed) {
                self.census.used.fetch_add(1, Relaxed);
                self.census
                    .used_bytes
                    .fetch_add(image.byte_len() as u64, Relaxed);
            }
        }
        Some(Sample {
            layer,
            bounds,
            image,
        })
    }
}

struct Production {
    offer: Offer,
    charge: Charge,
    shape: Rect,
    offset: (i32, i32),
}

struct Shared {
    slot: Arc<Slot>,
    build: Option<Production>,
    reads: Vec<(usize, Rect)>,
}

#[derive(Default)]
pub(super) struct PassProducts {
    ready: Vec<Sample>,
    shared: Vec<Shared>,
}

impl PassProducts {
    pub fn finish(mut self, scope: Option<&mut Parallelism>) -> Vec<Sample> {
        if self.shared.is_empty() {
            return self.ready;
        }
        // One caller per image. The pass already owns its lanes; never submit
        // a graph from a worker or reserve another native team for a small image.
        let build = |s: &mut Shared| s.build.take().unwrap().build();
        if let Some(lanes) = scope {
            lanes.for_each(&mut self.shared, build);
        } else {
            self.shared.iter_mut().for_each(build);
        }
        for s in self.shared {
            self.ready.extend(
                s.reads
                    .into_iter()
                    .filter_map(|(layer, rect)| s.slot.import(layer, rect)),
            );
        }
        self.ready.sort_unstable_by_key(|sample| sample.layer);
        self.ready
    }
}
#[cfg(feature = "product-census")]
#[derive(Default)]
struct Census {
    produced: AtomicU64,
    produced_bytes: AtomicU64,
    used: AtomicU64,
    used_bytes: AtomicU64,
    draws: AtomicU64,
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
            slot.pending.store(false, Release);
        }
    }
}
impl Production {
    fn build(self) {
        let Self {
            offer,
            charge,
            shape,
            offset,
        } = self;
        let Some(ink) = offer.0.upgrade().and_then(|s| s.ink.upgrade()) else {
            return;
        };
        let mut bits = vec![0; charge.1 as usize];
        let Ok(mut p) = Painter::new(&mut bits, shape.width, shape.height) else {
            return;
        };
        ink.issue(&mut p, offset);
        if p.finish().is_err() {
            return;
        }
        if let Some(slot) = offer.0.upgrade()
            && let Ok(image) =
                RasterImage::from_leased_bgra(bits, shape.width, shape.height, charge)
        {
            #[cfg(feature = "product-census")]
            {
                slot.census.produced.fetch_add(1, Relaxed);
                slot.census
                    .produced_bytes
                    .fetch_add(image.byte_len() as u64, Relaxed);
            }
            let _ = slot.ready.set(Arc::new(image));
        }
    }
}

type ApplicabilityKey = (usize, (i32, i32), u32, u32);
struct Demand<'a> {
    key: ApplicabilityKey,
    ink: &'a Arc<CanvasInk>,
    shape: Rect,
    first: usize,
    others: Vec<(usize, Rect)>,
    whole: usize,
}
impl Demand<'_> {
    fn saved_work(&self) -> usize {
        let pixels = u64::from(self.shape.width) * u64::from(self.shape.height);
        let blit = pixels.div_ceil(PIXELS_PER_REPLAY_UNIT) as usize;
        self.ink
            .raster_work()
            .saturating_sub(blit)
            .saturating_mul(self.whole.saturating_sub(1))
    }
    fn immediate(&self) -> bool {
        // Building replaces one replay. The remaining uses must cover a
        // context setup, allocation and the additional source reads.
        self.saved_work() >= SHARED_BUILD_UNITS
    }
}
struct Binding {
    slot: Arc<Slot>,
    deferred: Option<u64>,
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
    // A completed spare job can serve later issues, not other draws in this issue.
    observed: std::collections::HashMap<ApplicabilityKey, Observation>,
    prune_at: usize,
    bound: std::collections::HashMap<ApplicabilityKey, Binding>,
}
struct Observation {
    version: Weak<CanvasInk>,
    first: u64,
    last: u64,
}
pub(super) struct Equivalents {
    index: Mutex<Index>,
    issue: AtomicU64,
    bytes: Arc<AtomicU64>,
    limit: u64,
    capacity: usize,
    batch: usize,
    #[cfg(feature = "product-census")]
    census: Arc<Census>,
}
impl Equivalents {
    #[cfg(feature = "product-census")]
    pub fn census(&self) -> [u64; 5] {
        let c = &self.census;
        [
            &c.produced,
            &c.produced_bytes,
            &c.used,
            &c.used_bytes,
            &c.draws,
        ]
        .map(|v| v.load(Relaxed))
    }
    pub fn charged_bytes(&self) -> u64 {
        self.bytes.load(Relaxed)
    }
    pub fn new(limit: u64, entries: NonZeroUsize) -> Self {
        Self::with_batch(limit, entries, 1)
    }
    pub fn with_batch(limit: u64, entries: NonZeroUsize, batch: usize) -> Self {
        Self {
            index: Mutex::new(Index {
                observed: Default::default(),
                prune_at: entries.get(),
                bound: Default::default(),
            }),
            bytes: Default::default(),
            issue: Default::default(),
            limit,
            capacity: entries.get(),
            batch,
            #[cfg(feature = "product-census")]
            census: Default::default(),
        }
    }
    pub fn begin_issue(&self) -> u64 {
        self.issue.fetch_add(1, Relaxed)
    }

    #[cfg(test)]
    fn select(
        &self,
        candidates: &Arc<Vec<Candidate>>,
        target: Rect,
        area: &Region,
        spare: &mut SpareWork,
    ) -> Vec<Sample> {
        self.plan(self.begin_issue(), candidates, target, area, spare)
            .finish(None)
    }

    pub fn plan(
        &self,
        epoch: u64,
        candidates: &Arc<Vec<Candidate>>,
        target: Rect,
        area: &Region,
        spare: &mut SpareWork,
    ) -> PassProducts {
        let mut plan = PassProducts::default();
        if candidates.is_empty() || self.limit == 0 {
            return plan;
        }
        let Ok(mut index) = self.index.try_lock() else {
            return plan;
        };
        if index.observed.len() >= index.prune_at {
            index
                .observed
                .retain(|_, o| o.version.strong_count() > 0 && epoch.saturating_sub(o.last) <= 2);
            index.prune_at = (index.observed.len() * 2).max(self.capacity);
        }

        // First pin completed reads. A new allocation must not evict a live
        // consumer merely because it appears later in painter order.
        let mut missing = Vec::<Demand>::new();
        let mut groups = std::collections::HashMap::new();
        for c in candidates.iter() {
            let b = target.intersection(c.bounds);
            if b.is_empty() || !area.intersects(b) {
                continue;
            }
            let bytes = bytes_for(b.width, b.height);
            if bytes > self.limit || bytes > isize::MAX as u64 {
                continue;
            }
            if bytes / 4 > (c.ink.raster_work() as u64).saturating_mul(PIXELS_PER_REPLAY_UNIT) {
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
            if let Some(binding) = index.bound.get_mut(&key) {
                if binding.deferred == Some(epoch) {
                    continue;
                }
                // Observe pending before publication. A spare finishing during
                // this pass cannot switch the representation between reads.
                let pending = binding.slot.pending.load(Acquire);
                if let Some(sample) = binding.slot.import(c.layer, b) {
                    binding.select(candidates);
                    plan.ready.push(sample);
                    continue;
                }
                if pending {
                    binding.deferred = Some(epoch);
                    continue;
                }
            }
            // Only whole reads pay for a build, but every visible placement
            // must use the selected product, even across repair boundaries.
            let whole = usize::from(area.rects().iter().any(|r| r.intersection(b) == b));
            match groups.entry(key) {
                std::collections::hash_map::Entry::Occupied(g) => {
                    let i: usize = *g.get();
                    missing[i].whole += whole;
                    missing[i].others.push((c.layer, b));
                }
                std::collections::hash_map::Entry::Vacant(g) => {
                    g.insert(missing.len());
                    missing.push(Demand {
                        key,
                        ink: &c.ink,
                        shape: b,
                        first: c.layer,
                        others: Vec::new(),
                        whole,
                    });
                }
            }
        }
        missing.retain(|d| d.whole != 0);
        let mut reclaimed = false;
        missing.sort_unstable_by_key(|d| {
            std::cmp::Reverse((d.immediate(), d.saved_work(), d.ink.raster_work()))
        });
        for mut demand in missing {
            let key = demand.key;
            let b = demand.shape;
            let bytes = bytes_for(b.width, b.height);
            let now = demand.immediate();
            if !now {
                let o = index.observed.entry(key).or_insert_with(|| Observation {
                    version: Arc::downgrade(demand.ink),
                    first: epoch,
                    last: epoch,
                });
                o.last = epoch;
                if o.first == epoch || spare.task_count() >= self.batch {
                    continue;
                }
            }
            if (self.bytes.load(Relaxed) > self.limit - bytes || index.bound.len() >= self.capacity)
                && !reclaimed
            {
                index.bound.retain(|_, b| {
                    (b.slot.ready.get().is_some() || b.slot.pending.load(Relaxed))
                        && b.consumers.iter().any(|c| c.strong_count() != 0)
                });
                reclaimed = true;
            }
            if self.bytes.load(Relaxed) > self.limit - bytes {
                continue;
            }
            let make_slot = || {
                Arc::new(Slot {
                    ink: Arc::downgrade(demand.ink),
                    pending: false.into(),
                    ready: OnceLock::new(),
                    #[cfg(feature = "product-census")]
                    sampled: false.into(),
                    #[cfg(feature = "product-census")]
                    census: self.census.clone(),
                })
            };
            let slot = if index.bound.len() < self.capacity || index.bound.contains_key(&key) {
                let binding = index.bound.entry(key).or_insert_with(|| Binding {
                    slot: make_slot(),
                    deferred: None,
                    consumers: Vec::new(),
                });
                binding.select(candidates);
                binding.slot.clone()
            } else if now {
                // Directory pressure prevents retention, not transient reuse.
                make_slot()
            } else {
                continue;
            };
            slot.pending.store(true, Relaxed);
            self.bytes.fetch_add(bytes, Relaxed);
            let build = Production {
                offer: Offer(Arc::downgrade(&slot)),
                charge: Charge(self.bytes.clone(), bytes),
                shape: b,
                offset: key.1,
            };
            if now {
                demand.others.push((demand.first, b));
                plan.shared.push(Shared {
                    slot,
                    build: Some(build),
                    reads: demand.others,
                });
            } else {
                spare.offer(move |_| build.build());
            }
        }
        plan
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
    fn repeated_reads_use_one_current_product_in_draw_order_even_when_retention_is_full() {
        let clip = Rect {
            width: 96,
            height: 32,
            ..Default::default()
        };
        let make = |color| {
            Arc::new(CanvasInk::prepare(
                &vec![
                    Command::Ring {
                        center: (8., 8.),
                        radius: 6.,
                        thickness: 1.,
                        color: Color::rgb(color)
                    };
                    12
                ],
                1.,
                &mut Default::default(),
            ))
        };
        let a = make(1);
        let b = make(2);
        let scene = Sections::local_ink((0..6).map(|i| {
            (
                (i as u64).into(),
                if i % 2 == 0 { a.clone() } else { b.clone() },
                (i * 16, 0),
                clip,
            )
        }));
        let candidates = Candidate::declare(&scene);
        let bank = Equivalents::new(8192, NonZeroUsize::MIN);
        let mut spare = SpareWork::default();
        let plan = bank.plan(
            bank.begin_issue(),
            &candidates,
            clip,
            &clip.into(),
            &mut spare,
        );
        assert_eq!(plan.shared.len(), 2);
        assert!(spare.is_empty());
        let samples = plan.finish(None);
        assert_eq!(
            samples.iter().map(|s| s.layer).collect::<Vec<_>>(),
            (0..6).collect::<Vec<_>>()
        );
        assert!(Arc::ptr_eq(&samples[0].image, &samples[4].image));
        assert!(Arc::ptr_eq(&samples[1].image, &samples[3].image));
        assert!(!Arc::ptr_eq(&samples[0].image, &samples[1].image));
        let bytes = samples[0].image.byte_len() as u64;
        assert_eq!(bank.charged_bytes(), 2 * bytes);
        drop(samples);
        assert_eq!(bank.charged_bytes(), bytes);
        let partial = Rect { width: 16, ..clip };
        let cold = Equivalents::new(8192, NonZeroUsize::MIN);
        let epoch = cold.begin_issue();
        for _ in 0..2 {
            let pass = cold.plan(epoch, &candidates, clip, &partial.into(), &mut spare);
            assert!(pass.shared.is_empty());
            assert!(spare.is_empty(), "two passes are still one frame");
        }
        cold.plan(
            cold.begin_issue(),
            &candidates,
            clip,
            &partial.into(),
            &mut spare,
        );
        assert_eq!(spare.task_count(), 1);
    }

    #[test]
    fn repair_cuts_share_a_paid_product_but_cannot_fund_one() {
        let clip = Rect {
            width: 128,
            height: 32,
            ..Default::default()
        };
        let ink = Arc::new(CanvasInk::prepare(
            &vec![
                Command::Ring {
                    center: (10., 10.),
                    radius: 7.,
                    thickness: 1.,
                    color: Color::rgb(1),
                };
                12
            ],
            1.,
            &mut Default::default(),
        ));
        let scene = Sections::local_ink(
            (0..4).map(|i| ((i as u64).into(), ink.clone(), (32 * i, 0), clip)),
        );
        let candidates = Candidate::declare(&scene);
        let bank = Equivalents::new(8192, NonZeroUsize::MIN);
        let mut spare = SpareWork::default();
        let slivers = Region::new((0..4).map(|i| Rect {
            x: 32 * i + 10,
            width: 3,
            ..clip
        }));
        for _ in 0..2 {
            assert!(
                bank.select(&candidates, clip, &slivers, &mut spare)
                    .is_empty()
            );
        }
        assert!(spare.is_empty());
        let area = Rect {
            x: 10,
            width: 118,
            ..clip
        }
        .into();
        for _ in 0..2 {
            let samples = bank.select(&candidates, clip, &area, &mut spare);
            assert_eq!(samples.len(), 4);
            assert!(
                samples
                    .iter()
                    .all(|s| Arc::ptr_eq(&s.image, &samples[0].image))
            );
        }
    }

    #[test]
    fn sparse_marks_do_not_buy_a_window_sized_raster() {
        let clip = Rect {
            width: 1000,
            height: 700,
            ..Default::default()
        };
        let ink = Arc::new(CanvasInk::prepare(
            &[10., 680.].map(|n| Command::Ring {
                center: (n, n),
                radius: 5.,
                thickness: 2.,
                color: Color::rgb(1),
            }),
            1.,
            &mut Default::default(),
        ));
        let candidates = Candidate::declare(&Sections::local_ink([(1.into(), ink, (0, 0), clip)]));
        let bank = Equivalents::new(4 * 1024 * 1024, NonZeroUsize::MIN);
        let mut spare = SpareWork::default();
        for _ in 0..3 {
            assert!(
                bank.select(&candidates, clip, &clip.into(), &mut spare)
                    .is_empty()
            );
        }
        assert!(spare.is_empty());
    }
    #[test]
    fn same_issue_fanout_is_not_future_demand_and_a_new_crop_needs_its_own_evidence() {
        let ink = Arc::new(CanvasInk::prepare(
            &[Command::Ring {
                center: (8., 8.),
                radius: 6.,
                thickness: 1.,
                color: Color::rgb(1),
            }],
            1.,
            &mut Default::default(),
        ));
        let clip = Rect {
            width: 90,
            height: 30,
            ..Default::default()
        };
        let scene = Sections::local_ink(
            [4, 26, 48]
                .into_iter()
                .map(|x| ((x as u64).into(), ink.clone(), (x, 0), clip)),
        );
        let candidates = Candidate::declare(&scene);
        let bank = Equivalents::new(8192, 8.try_into().unwrap());
        let mut spare = SpareWork::default();
        bank.select(&candidates, clip, &clip.into(), &mut spare);
        assert!(spare.is_empty());
        let crop = Rect {
            x: 10,
            width: 7,
            ..clip
        };
        bank.select(&candidates, crop, &crop.into(), &mut spare);
        assert!(spare.is_empty());
        bank.select(&candidates, clip, &clip.into(), &mut spare);
        assert_eq!(spare.task_count(), 1);
    }
    #[test]
    fn product_capacity_does_not_erase_evidence_in_a_wider_scan() {
        let clip = Rect {
            width: 32,
            height: 24,
            ..Default::default()
        };
        let inks: Vec<_> = (1..=5)
            .map(|n| {
                let ops = vec![
                    Command::Ring {
                        center: (4., 4.),
                        radius: 3.,
                        thickness: 1.,
                        color: Color::rgb(n)
                    };
                    n as usize
                ];
                Arc::new(CanvasInk::prepare(&ops, 1., &mut Default::default()))
            })
            .collect();
        let scene = Sections::local_ink(
            inks.iter()
                .enumerate()
                .map(|(i, ink)| ((i as u64).into(), ink.clone(), (0, 0), clip)),
        );
        let candidates = Candidate::declare(&scene);
        let bank = Equivalents::with_batch(4096, 2.try_into().unwrap(), 2);
        let mut spare = SpareWork::default();
        let full = Region::from(clip);
        assert!(bank.select(&candidates, clip, &full, &mut spare).is_empty());
        assert!(spare.is_empty());
        bank.select(&candidates, clip, &full, &mut spare);
        assert_eq!(spare.task_count(), 2);
        let index = bank.index.lock().unwrap();
        for ink in &inks[3..] {
            assert!(index.bound.keys().any(|k| k.0 == Arc::as_ptr(ink) as usize));
        }
        drop(index);
        drop(spare);
        assert_eq!(bank.charged_bytes(), 0);
    }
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
