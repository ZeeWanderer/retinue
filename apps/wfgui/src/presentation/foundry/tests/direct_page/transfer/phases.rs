use super::*;
use std::collections::BTreeMap;

pub(super) enum Mark {
    WorkerStart,
    CopyStart,
    PaintStart,
    ReplayStart,
    FinishStart,
    Finished,
    WorkerEnd,
    Returned,
}
pub(super) trait Probe: Default + Send + 'static {
    fn mark(&mut self, step: Mark);
}
impl Probe for () {
    fn mark(&mut self, _: Mark) {}
}

#[derive(Default)]
struct Timeline([Option<Instant>; 8]);
impl Probe for Timeline {
    fn mark(&mut self, step: Mark) {
        self.0[step as usize] = Some(Instant::now());
    }
}
impl Timeline {
    fn intervals(self, start: Instant, end: Instant) -> BTreeMap<&'static str, u64> {
        let names = [
            "dispatch",
            "output_plan",
            "copy",
            "painter_setup",
            "replay",
            "native_finish",
            "worker_return",
            "owner_wake",
            "accept",
        ];
        let mut previous = start;
        let result: BTreeMap<_, _> = names
            .into_iter()
            .zip(
                self.0
                    .map(|t| t.expect("expected both transfer and native repaint"))
                    .into_iter()
                    .chain([end]),
            )
            .map(|(name, t)| {
                let ns = t.checked_duration_since(previous).unwrap().as_nanos() as u64;
                previous = t;
                (name, ns)
            })
            .collect();
        assert_eq!(
            result.values().sum::<u64>(),
            (end - start).as_nanos() as u64
        );
        result
    }
}

#[test]
#[ignore = "same Foundry events with non-overlapping worker and owner clocks"]
fn desktop_foundry_output_phases() {
    crate::presentation::frame_metrics::block(|path, scale, _, done| {
        let copy = match path {
            "transfer-traced" => CopyMode::Serial,
            "transfer-rows-traced" => CopyMode::SharedRows,
            _ => panic!("unexpected traced path {path}"),
        };
        let mut intervals = BTreeMap::new();
        let samples = measured_with(
            scale,
            Some(copy),
            true,
            false,
            done,
            |event, start, end, t: Timeline| {
                if matches!(event, "asset" | "reorder") {
                    intervals.insert(event.to_owned(), t.intervals(start, end));
                }
            },
        );
        assert_eq!(intervals.len(), 2);
        serde_json::json!({"frames":samples,"phases_ns":intervals})
    });
}
