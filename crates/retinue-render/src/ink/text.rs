//! Preparing an immutable face/size is a text resource operation, not a draw
//! operation. Only the bound runs own the native faces, including in flight.
use crate::{
    Color,
    painter::{
        Painter, PainterError,
        blend2d::font::{outline::Outline, sample},
    },
    resources::{CacheStats, Resource, ResourceCache},
    text::{GlyphRun, PreparedFont},
};
use std::{
    collections::HashMap,
    sync::{Arc, Weak},
};

#[derive(Default)]
pub struct FontBindings {
    fonts: HashMap<((u64, u32), u32), Weak<PreparedFont>>,
    outlines: Option<ResourceCache<u64, Outline>>,
    samples: Option<(Arc<sample::Budget>, HashMap<u64, Weak<sample::Slot>>)>,
}
pub struct BoundRun {
    run: GlyphRun,
    font: Arc<PreparedFont>,
    outline: Option<Resource<Outline>>,
    sample: Option<Arc<sample::Slot>>,
}
pub struct SamplePreparation(super::optional::Queue<sample::Offer>);
impl SamplePreparation {
    /// Quiesce the last admitted batch for isolated resource measurement,
    /// outside the frame trace. Unscheduled offers are not drained.
    pub fn finish_admitted(&mut self) {
        self.0.finish_admitted();
    }
    /// Called after acceptance, not from a drawing job. Rejected offers
    /// become eligible again on subsequent actual demand.
    pub fn after_accept(
        &mut self,
        pool: &crate::work::Executor,
        foreground_nodes: std::num::NonZeroUsize,
    ) -> bool {
        self.0.pump(pool, foreground_nodes)
    }
}
impl FontBindings {
    /// Eager experimental control. Bound runs own their chosen geometry;
    /// the optional budget retains otherwise-unused products across binds.
    pub fn with_run_outlines(warm_bytes: usize) -> Self {
        Self {
            outlines: Some(ResourceCache::new(warm_bytes)),
            ..Self::default()
        }
    }
    pub fn outline_stats(&self) -> Option<CacheStats> {
        self.outlines.as_ref().map(ResourceCache::stats)
    }
    /// Forced first-use control; this is not the asynchronous admission policy.
    pub fn with_sampled_runs(pixel_bytes: usize) -> Self {
        Self {
            samples: Some((Arc::new(sample::Budget::new(pixel_bytes)), HashMap::new())),
            ..Self::default()
        }
    }
    pub fn with_deferred_samples(
        pixel_bytes: usize,
        pending_offers: usize,
    ) -> (Self, SamplePreparation) {
        let (tx, queue) = super::optional::queue(pending_offers);
        let mut budget = sample::Budget::new(pixel_bytes);
        budget.offers = Some(tx);
        (
            Self {
                samples: Some((Arc::new(budget), HashMap::new())),
                ..Self::default()
            },
            SamplePreparation(queue),
        )
    }
    /// Live coverage pixel bytes (including native reads), total successful builds.
    pub fn sample_stats(&self) -> Option<(usize, usize)> {
        self.samples.as_ref().map(|(b, _)| b.stats())
    }
    pub fn reclaim(&mut self) {
        self.fonts.retain(|_, v| v.strong_count() != 0);
        if let Some((_, slots)) = &mut self.samples {
            slots.retain(|_, v| v.strong_count() != 0);
        }
    }
    pub fn bind(&mut self, run: &GlyphRun) -> Result<BoundRun, PainterError> {
        let entry = self
            .fonts
            .entry((run.font().identity(), run.size().to_bits()))
            .or_default();
        let font = match entry.upgrade() {
            Some(font) => font,
            None => {
                let font = Arc::new(PreparedFont::new(run.font(), run.size())?);
                *entry = Arc::downgrade(&font);
                font
            }
        };
        let outline = self.outlines.as_mut().and_then(|store| {
            let key = run.fingerprint();
            if let Some(found) = store.get(&key) {
                // Hash narrows lookup; it is not an equivalence proof.
                return (found.run == *run).then_some(found);
            }
            Outline::new(&font, run)
                .ok()
                .map(|path| store.insert(key, path))
        });
        let sample = self.samples.as_mut().and_then(|(budget, slots)| {
            let entry = slots.entry(run.fingerprint()).or_default();
            if let Some(live) = entry.upgrade() {
                return (live.run == *run).then_some(live);
            }
            let slot = Arc::new(sample::Slot::new(run.clone(), budget.clone()));
            *entry = Arc::downgrade(&slot);
            Some(slot)
        });
        Ok(BoundRun {
            run: run.clone(),
            font,
            outline,
            sample,
        })
    }
}
impl BoundRun {
    pub fn same_glyphs(&self, other: &Self) -> bool {
        self.run == other.run
    }
    pub(super) fn matches(&self, run: &GlyphRun) -> bool {
        self.run == *run
    }
    pub fn draw(&self, p: &mut Painter<'_>, origin: (f64, f64), color: Color) {
        self.draw_scaled(p, origin, 1., color);
    }
    pub(super) fn draw_scaled(
        &self,
        p: &mut Painter<'_>,
        origin: (f64, f64),
        scale: f64,
        color: Color,
    ) {
        if self
            .sample
            .as_ref()
            .is_some_and(|slot| slot.draw(p, &self.font, origin, scale, color))
        {
            return;
        }
        if let Some(path) = &self.outline {
            path.draw(p, origin, scale, color);
        } else {
            p.draw_glyph_run(&self.font, &self.run, origin, scale, color);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        Rect,
        damage::Region,
        text::{Blob, Font, FontData, Glyph, Hinting},
    };
    use std::num::NonZeroU32;

    fn run() -> GlyphRun {
        let face = Font::new(FontData::new(
            Blob::new(Arc::new(
                include_bytes!("../../../../assets/fonts/roboto/Roboto-Regular.ttf").to_vec(),
            )),
            0,
        ))
        .unwrap();
        GlyphRun::new(
            face,
            18.,
            vec![
                Glyph {
                    id: 42,
                    x: 2.25,
                    y: 24.5,
                },
                Glyph {
                    id: 42,
                    x: 4.5,
                    y: 24.125,
                },
                Glyph {
                    id: 68,
                    x: 19.5,
                    y: 24.5,
                },
            ],
            Hinting::None,
        )
        .unwrap()
    }
    #[test]
    fn deferred_samples_ignore_retired_work_and_retry_after_admission_denial() {
        use crate::work::{Executor, Limits};
        use std::num::NonZeroUsize;
        let pool = |lanes, tasks| {
            Executor::new(Limits {
                participants: NonZeroUsize::new(lanes).unwrap(),
                tasks,
            })
        };
        let (mut owner, mut jobs) = FontBindings::with_deferred_samples(8192, 1);
        let source = run();
        let paint = |b: &BoundRun| {
            let mut pixels = vec![0; 64 * 48 * 4];
            let mut p = Painter::with_threads(&mut pixels, 64, 48, NonZeroU32::MIN).unwrap();
            b.draw(&mut p, (1.375, 2.125), Color::rgb(0xffffff));
            p.finish().unwrap();
            pixels
        };
        let direct = paint(&FontBindings::default().bind(&source).unwrap());
        let submit = |q: &mut SamplePreparation, p: &Executor| q.after_accept(p, NonZeroUsize::MIN);
        let two = pool(2, 2);
        let old = owner.bind(&source).unwrap();
        assert_eq!(paint(&old), direct);
        let pause = two.pause_background();
        assert!(submit(&mut jobs, &two));
        drop(old);
        let next = owner.bind(&source).unwrap();
        drop(pause);
        jobs.finish_admitted();
        assert_eq!(owner.sample_stats(), Some((0, 0)));
        for denied in [pool(1, 2), pool(2, 1)] {
            assert_eq!(paint(&next), direct);
            assert!(!submit(&mut jobs, &denied));
            assert_eq!(owner.sample_stats(), Some((0, 0)));
        }
        assert_eq!(paint(&next), direct);
        assert!(submit(&mut jobs, &two));
        jobs.finish_admitted();
        assert_eq!(owner.sample_stats().unwrap().1, 1);
        assert!(
            paint(&next)
                .iter()
                .zip(direct)
                .all(|(a, b)| a.abs_diff(b) <= 2)
        );
        assert!(!submit(&mut jobs, &two));
    }
    #[test]
    fn occupied_optional_lane_does_not_delay_hosted_text_issue() {
        use crate::work::{Executor, Graph, Limits, Priority};
        use std::{num::NonZeroUsize, sync::mpsc, time::Duration};
        let width = NonZeroUsize::new(2).unwrap();
        let pool = Executor::new(Limits {
            participants: width,
            tasks: 2,
        });
        let timeout = Duration::from_secs(5);
        let (started, entered) = mpsc::channel();
        let (release, gate) = mpsc::channel();
        let mut job = Graph::default();
        job.add(&[], NonZeroUsize::MIN, move |_| {
            started.send(()).unwrap();
            gate.recv_timeout(timeout)
                .expect("foreground waited for optional job");
            Ok(())
        });
        let busy = pool.submit_spare(job, NonZeroUsize::MIN).unwrap();
        entered.recv_timeout(timeout).unwrap();
        let (mut owner, mut jobs) = FontBindings::with_deferred_samples(8192, 4);
        let live = Arc::new(owner.bind(&run()).unwrap());
        let in_issue = live.clone();
        let pause = pool.pause_background();
        assert_eq!(pause.available_width(width), NonZeroUsize::MIN);
        let mut graph = Graph::default();
        let mut out =
            graph.add_parallel_owned(&[], pause.available_width(width), move |_, workers| {
                let mut pixels = vec![0; 64 * 48 * 4];
                let mut p = Painter::hosted(&mut pixels, 64, 48, workers).unwrap();
                in_issue.draw(&mut p, (1., 2.), Color::rgb(0xffffff));
                p.finish().unwrap();
                Ok(pixels)
            });
        let (wake, accepted) = mpsc::channel();
        pool.submit(graph, Priority::Foreground, move || {
            wake.send(()).unwrap();
        })
        .unwrap();
        accepted.recv_timeout(timeout).unwrap();
        assert!(out.take().unwrap().unwrap().iter().any(|&v| v != 0));
        assert_eq!(owner.sample_stats(), Some((0, 0)));
        // A third admitted graph would occupy the next required task's slot.
        assert!(!jobs.after_accept(&pool, NonZeroUsize::MIN));
        release.send(()).unwrap();
        assert_eq!(busy.wait().unwrap().completed, 1);
        drop(pause);
        assert_eq!(pool.pause_background().available_width(width), width);
    }
    #[test]
    fn selected_sample_survives_pressure_even_when_not_drawn() {
        use crate::work::{Executor, Limits};
        use std::num::NonZeroUsize;
        let source = run();
        let other = GlyphRun::new(
            source.font().clone(),
            source.size(),
            source.glyphs().iter().copied().rev().collect::<Vec<_>>(),
            source.hinting(),
        )
        .unwrap();
        assert_ne!(source.fingerprint(), other.fingerprint());
        assert_eq!(source.ink_bounds(), other.ink_bounds());
        let draw = |bound: &BoundRun| {
            let mut bytes = vec![0; 64 * 48 * 4];
            let mut p = Painter::with_threads(&mut bytes, 64, 48, NonZeroU32::MIN).unwrap();
            bound.draw(&mut p, (0., 0.), Color::rgb(0xffffff));
            p.finish().unwrap();
            bytes
        };
        let bytes = {
            let mut probe = FontBindings::with_sampled_runs(8192);
            let b = probe.bind(&source).unwrap();
            draw(&b);
            probe.sample_stats().unwrap().0
        };
        assert!(bytes > 0);
        let (mut bindings, mut jobs) = FontBindings::with_deferred_samples(bytes, 4);
        let pool = Executor::new(Limits {
            participants: NonZeroUsize::new(2).unwrap(),
            tasks: 2,
        });
        let pump = |jobs: &mut SamplePreparation| {
            let admitted = jobs.after_accept(&pool, NonZeroUsize::MIN);
            jobs.finish_admitted();
            admitted
        };
        let a = bindings.bind(&source).unwrap();
        let second_consumer = bindings.bind(&source).unwrap();
        let b = bindings.bind(&other).unwrap();
        draw(&a);
        assert!(pump(&mut jobs));
        drop(a);
        let direct = draw(&FontBindings::default().bind(&other).unwrap());
        for _ in 0..4 {
            assert_eq!(draw(&b), direct);
            assert!(!pump(&mut jobs), "pinned capacity cannot fund a new job");
            bindings.reclaim();
            assert_eq!(bindings.sample_stats(), Some((bytes, 1)));
        }
        drop(second_consumer);
        assert_eq!(bindings.sample_stats(), Some((0, 1)));
        draw(&b);
        assert!(pump(&mut jobs));
        assert_eq!(bindings.sample_stats(), Some((bytes, 2)));
    }
    #[test]
    fn selected_outlines_survive_zero_warm_budget_until_last_consumer_releases() {
        let mut owner = FontBindings::with_run_outlines(0);
        let source = run();
        let first = owner.bind(&source).unwrap();
        let other = owner.bind(&source).unwrap();
        let s = owner.outline_stats().unwrap();
        assert!(s.live_bytes > 0 && s.retained_bytes == s.live_bytes);
        assert_eq!((s.misses, s.hits, s.cached_bytes), (1, 1, 0));
        drop(first);
        assert_eq!(owner.outline_stats().unwrap().retained_bytes, s.live_bytes);
        drop(other);
        assert_eq!(owner.outline_stats().unwrap().live_bytes, 0);
    }
    #[test]
    fn sampled_pixel_charge_outlives_the_last_selection_during_native_issue() {
        let mut owner = FontBindings::with_sampled_runs(8192);
        let bound = owner.bind(&run()).unwrap();
        let mut bytes = vec![0; 64 * 64 * 4];
        let mut p = Painter::with_threads(&mut bytes, 64, 64, NonZeroU32::new(4).unwrap()).unwrap();
        bound.draw(&mut p, (1.5, 2.25), Color::rgb(0xffffff));
        let before = owner.sample_stats().unwrap();
        assert!(before.0 > 0 && before.1 == 1);
        drop(bound);
        assert_eq!(owner.sample_stats(), Some(before));
        p.finish().unwrap();
        assert_eq!(owner.sample_stats(), Some((0, 1)));
        assert!(bytes.iter().any(|&v| v != 0));
    }
    #[test]
    fn sampled_text_shares_only_compatible_coverage_and_falls_back_under_pressure() {
        let source = run();
        let paint = |bound: &BoundRun, x, scale| {
            let mut bytes = vec![29; 120 * 80 * 4];
            let mut p =
                Painter::with_threads(&mut bytes, 120, 80, NonZeroU32::new(4).unwrap()).unwrap();
            p.repair(&Region::new([
                Rect {
                    x: 3,
                    y: 5,
                    width: 27,
                    height: 64,
                },
                Rect {
                    x: 34,
                    y: 1,
                    width: 75,
                    height: 78,
                },
            ]));
            bound.draw_scaled(&mut p, (x, 1.125), scale, Color::rgba(68, 205, 111, 181));
            p.finish().unwrap();
            bytes
        };
        let direct = FontBindings::default().bind(&source).unwrap();
        for budget in [0, 100_000] {
            let mut bindings = FontBindings::with_sampled_runs(budget);
            let one = bindings.bind(&source).unwrap();
            let two = bindings.bind(&source).unwrap();
            assert!(Arc::ptr_eq(
                one.sample.as_ref().unwrap(),
                two.sample.as_ref().unwrap()
            ));
            paint(&one, -1000., 1.2);
            assert_eq!(bindings.sample_stats(), Some((0, 0)));
            for (x, scale) in [
                (1.375, 1.2),
                (9.375, 1.2),
                (9.25, 1.2),
                (1.375, 1.75),
                (-2.625, 1.2),
            ] {
                let expected = paint(&direct, x, scale);
                let got = paint(&two, x, scale);
                let max = expected
                    .iter()
                    .zip(&got)
                    .map(|(a, b)| a.abs_diff(*b))
                    .max()
                    .unwrap();
                assert!(max <= 2, "coverage error {max} at {x}, scale {scale}");
            }
            drop(one);
            let (bytes, builds) = bindings.sample_stats().unwrap();
            assert_eq!(builds, usize::from(budget != 0));
            assert_eq!(bytes > 0, budget != 0);
            drop(two);
            assert_eq!(bindings.sample_stats(), Some((0, builds)));
        }
    }
    #[test]
    fn outline_substitution_preserves_overlapping_glyphs_phase_clip_and_queued_lifetime() {
        let run = run();
        let clip = Rect {
            x: 10,
            y: 3,
            width: 40,
            height: 36,
        };
        for width in [1, 4] {
            for scale in [1., 1.2, 1.75] {
                let paint = |mut owner: FontBindings| {
                    let bound = owner.bind(&run).unwrap();
                    drop(owner);
                    let mut bytes = vec![0; 64 * 56 * 4];
                    let mut p =
                        Painter::with_threads(&mut bytes, 64, 56, NonZeroU32::new(width).unwrap())
                            .unwrap();
                    p.repair(&Region::new([clip]));
                    p.viewport(clip, (3, -4), |p| {
                        bound.draw_scaled(p, (1.375, 2.125), scale, Color::rgba(202, 130, 54, 177))
                    });
                    drop(bound);
                    p.finish().unwrap();
                    bytes
                };
                let a = paint(FontBindings::default());
                let b = paint(FontBindings::with_run_outlines(0));
                assert!(a.iter().any(|v| *v != 0));
                let max = a.iter().zip(b).map(|(a, b)| a.abs_diff(b)).max().unwrap();
                assert!(max <= 2, "scale={scale} width={width} max={max}");
            }
        }
    }
}
