//! Input events, domain replies and sample boundaries for whole-panel tests.
use super::*;
use crate::data::evaluation::{Evaluation, Results};
use std::time::{Duration, Instant};

#[derive(Clone, Copy)]
pub(super) enum Event {
    Open,
    Item,
    Tick,
    Results,
    Replace,
    Filter,
    Drag,
    Dismiss,
}
pub(super) const TRACE: &[(&str, u64, Event)] = &[
    ("open", 0, Event::Open),
    ("item", 30, Event::Item),
    ("item-settled", 650, Event::Tick),
    ("results", 700, Event::Results),
    ("expanding", 755, Event::Tick),
    ("expanded", 1350, Event::Tick),
    ("replacement", 1400, Event::Replace),
    ("filter", 1500, Event::Filter),
    ("collapsing", 1555, Event::Tick),
    ("collapsed", 2150, Event::Tick),
    ("drag", 2200, Event::Drag),
    ("dismiss", 2300, Event::Dismiss),
];

pub(super) fn trace(dense: bool) -> Vec<(&'static str, u64, Event)> {
    let mut events = TRACE.to_vec();
    if dense {
        for start in [700, 1500] {
            for n in 1..35 {
                events.push(("motion", start + 16 * n, Event::Tick));
            }
        }
        events.sort_by_key(|x| x.1);
    }
    events
}

#[derive(serde::Deserialize)]
pub(super) struct Replies {
    evaluation: Evaluation,
    results: Results,
}
pub(super) fn apply(
    event: Event,
    model: &mut EvaluateModel,
    input: &mut Interaction,
    replies: &Replies,
) {
    match event {
        Event::Open => {
            let id = model.copy();
            assert!(model.copied(id, "test item".into()));
        }
        Event::Item => model.evaluated(model.generation, replies.evaluation.clone()),
        Event::Tick => (),
        Event::Results => model.searched(model.generation, replies.results.clone()),
        Event::Replace => {
            let mut results = replies.results.clone();
            assert!(results.listings.len() > 1);
            results.listings.reverse();
            model.refresh_results();
            model.searched(model.generation, results);
        }
        Event::Filter => {
            model.filters[0].enabled = !model.filters[0].enabled;
            model.invalidate();
        }
        Event::Drag => input.position = Some((65, 58)),
        Event::Dismiss => model.dismiss(),
    }
}

pub(super) fn sampled_hits(
    size: (u32, u32),
    hit: impl Fn(f64, f64) -> Option<Target>,
) -> Vec<(u32, u32, String)> {
    let mut hits = Vec::new();
    for y in (5..size.1).step_by(13) {
        for x in (7..size.0).step_by(17) {
            if let Some(target) = hit(f64::from(x) + 0.5, f64::from(y) + 0.5) {
                hits.push((x, y, format!("{target:?}")));
            }
        }
    }
    hits
}

pub(super) fn measure_trace<F>(
    path: &str,
    percent: u32,
    setup: impl FnOnce(Frame) -> F,
) -> serde_json::Value
where
    F: FnMut(&EvaluateModel, &Interaction, Instant) -> (Instant, usize, usize, u64),
{
    use rustix::time::{ClockId, clock_gettime};
    let cpu = || {
        let t = clock_gettime(ClockId::ProcessCPUTime);
        t.tv_sec as u64 * 1_000_000_000 + t.tv_nsec as u64
    };
    let kib = |file: &str, key: &str| -> Option<u64> {
        std::fs::read_to_string(file)
            .ok()?
            .lines()
            .find_map(|l| l.strip_prefix(key)?.split_whitespace().next()?.parse().ok())
    };
    let replies: Replies = serde_json::from_slice(include_bytes!(
        "../../../../tests/fixtures/evaluate-reference.json"
    ))
    .unwrap();
    let events = trace(true);
    let scale = percent as f32 / 100.;
    let frame = Frame {
        size: (1100, 800),
        scale,
        zoom: scale,
        phase: 0.,
    };
    let mut samples = Vec::with_capacity(events.len());
    let cold = Instant::now();
    let mut paint = setup(frame);
    let mut model = EvaluateModel::new("Forbidden Rites".into());
    let mut input = Interaction::default();
    let setup_ns = cold.elapsed().as_nanos() as u64;
    let before = cpu();
    #[cfg(feature = "issue-census")]
    let census = std::env::var_os("FRAME_LAB_COUNT_ISSUES").is_some();
    #[cfg(feature = "issue-census")]
    let mut counts = Vec::new();
    for (event, ms, change) in events {
        #[cfg(feature = "issue-census")]
        if census {
            retinue_render::ink::census::begin_frame();
        }
        let start = Instant::now();
        apply(change, &mut model, &mut input, &replies);
        let (prepared, isolations, hits, pixels) =
            paint(&model, &input, cold + Duration::from_millis(ms));
        let total = start.elapsed();
        #[cfg(feature = "issue-census")]
        if census {
            counts.push(serde_json::json!({"event":event,"logical_ms":ms,
                "native":retinue_render::ink::census::finish_frame(),
                "isolations":isolations,"ready_isolations":hits,"scratch_pixels":pixels}));
        }
        samples.push((
            event,
            ms,
            (prepared - start).as_nanos() as u64,
            total.as_nanos() as u64,
            isolations,
            hits,
            pixels,
        ));
    }
    let trace_cpu_ns = cpu() - before;
    #[cfg(feature = "issue-census")]
    if census {
        return serde_json::json!({"path":path,"scale_pct":percent,"frames":counts});
    }
    serde_json::json!({"path":path,"scale_pct":percent,"setup_ns":setup_ns,"trace_cpu_ns":trace_cpu_ns,
        "after_trace_pss_kib":kib("/proc/self/smaps_rollup","Pss:"),"process_peak_rss_kib":kib("/proc/self/status","VmHWM:"),"samples":samples})
}
