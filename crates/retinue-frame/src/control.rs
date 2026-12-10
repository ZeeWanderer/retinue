//! Synchronous driver for the headless experiment, not a compositor callback.
use crate::surface::{
    Drawn,
    repair::{Plan, Revision},
};
use crate::surface::{Target, repair::output::Offer};
use retinue_render::{
    damage::Region,
    painter::PainterError,
    work::{Executor, Graph, Parallelism, Priority},
};
use std::num::NonZeroUsize;

type Buffer = Target<Vec<u8>>;

/// For analytic draws in the lab: compare the candidate's repair with its own
/// fresh output. Integer copies, unchanged bytes and synthetic flat fills have
/// separate exact tests; the shipping renderer is not the reference here.
pub fn check_native_repair(actual: &[u8], fresh: &[u8], event: &str) {
    assert_eq!(actual.len(), fresh.len(), "{event}: invalid target size");
    if let Some((i, (a, b))) = actual
        .iter()
        .zip(fresh)
        .enumerate()
        .find(|(_, (a, b))| a.abs_diff(**b) > 2)
    {
        panic!("{event}: repaired byte {i} is {a}, fresh candidate is {b}");
    }
}

pub fn reachable_actions(probes: &[(u32, u32, String)]) -> std::collections::BTreeSet<&str> {
    probes.iter().map(|(_, _, name)| name.as_str()).collect()
}

#[derive(Default)]
pub struct Traffic {
    pub copied: u64,
    pub shifted: u64,
    pub painted: u64,
}

/// A distinct backing is moved, not cloned, for the duration of the job.
pub fn joined_output<S: Send + 'static, T: Default + Send + 'static>(
    pool: &Executor,
    width: NonZeroUsize,
    plan: Plan<S, Vec<u8>>,
    source: Option<Buffer>,
    offer: Option<Offer>,
    paint: impl FnOnce(&S, &Region, &mut [u8], &mut Parallelism) -> Result<T, PainterError>
    + Send
    + 'static,
) -> (Drawn<Revision<S>, Vec<u8>>, Option<Buffer>, Traffic, T) {
    let (drawn, source, traffic, stats, ()) = joined_output_with(
        pool,
        width,
        plan,
        source,
        offer,
        (),
        |scene, region, bytes, workers, ()| paint(scene, region, bytes, workers),
    );
    (drawn, source, traffic, stats)
}

/// Carry producer-owned state with the issue lease. Skipped repairs return it
/// untouched; publishing a frame does not own or copy the producer's memory.
pub fn joined_output_with<S: Send + 'static, T: Default + Send + 'static, A: Send + 'static>(
    pool: &Executor,
    width: NonZeroUsize,
    plan: Plan<S, Vec<u8>>,
    source: Option<Buffer>,
    offer: Option<Offer>,
    state: A,
    paint: impl FnOnce(&S, &Region, &mut [u8], &mut Parallelism, &mut A) -> Result<T, PainterError>
    + Send
    + 'static,
) -> (Drawn<Revision<S>, Vec<u8>>, Option<Buffer>, Traffic, T, A) {
    observed_output(
        pool,
        width,
        plan,
        source,
        offer,
        CopyMode::Serial,
        state,
        |_, _| {},
        paint,
    )
}

#[derive(Clone, Copy)]
pub enum CopyMode {
    Serial,
    SharedRows,
}

/// Boundaries on the worker, not durations inferred from sums across lanes.
/// The ordinary driver supplies a zero-sized observer and reads no clock.
pub enum OutputPoint {
    WorkerStart,
    CopyStart,
    WorkerEnd,
}

pub fn observed_output<S: Send + 'static, T: Default + Send + 'static, A: Send + 'static>(
    pool: &Executor,
    width: NonZeroUsize,
    plan: Plan<S, Vec<u8>>,
    source: Option<Buffer>,
    offer: Option<Offer>,
    copy: CopyMode,
    mut state: A,
    mark: impl Fn(&mut A, OutputPoint) + Send + 'static,
    paint: impl FnOnce(&S, &Region, &mut [u8], &mut Parallelism, &mut A) -> Result<T, PainterError>
    + Send
    + 'static,
) -> (Drawn<Revision<S>, Vec<u8>>, Option<Buffer>, Traffic, T, A) {
    if plan.repair().is_empty() {
        let drawn = plan
            .issue::<PainterError>(|_, _, _| unreachable!())
            .map_err(|(_, e)| e)
            .unwrap();
        return (drawn, source, Traffic::default(), T::default(), state);
    }
    let mut graph = Graph::default();
    let mut result = graph.add_parallel_owned(&[], width, move |_, workers| {
        mark(&mut state, OutputPoint::WorkerStart);
        let readable = source
            .as_ref()
            .and_then(|t| t.readable())
            .map(|(s, b)| (s, b.as_slice()));
        let mut traffic = Traffic::default();
        let mut stats = T::default();
        let drawn = plan
            .issue_output(readable, offer.as_ref(), |page, out, bytes| {
                traffic = Traffic {
                    copied: out.copied(),
                    shifted: out.translated_pixels(),
                    painted: out.repair().area(),
                };
                mark(&mut state, OutputPoint::CopyStart);
                stats = match copy {
                    CopyMode::Serial => {
                        out.execute(bytes, |bytes, r| paint(page, r, bytes, workers, &mut state))?
                    }
                    CopyMode::SharedRows => {
                        out.copy_on_team(bytes, workers);
                        if out.repair().is_empty() {
                            T::default()
                        } else {
                            paint(page, out.repair(), bytes, workers, &mut state)?
                        }
                    }
                };
                Ok::<_, PainterError>(())
            })
            .map_err(|(_, e)| e)
            .unwrap();
        mark(&mut state, OutputPoint::WorkerEnd);
        Ok((drawn, source, traffic, stats, state))
    });
    pool.submit(graph, Priority::Foreground, || {})
        .unwrap()
        .wait()
        .unwrap();
    result.take().unwrap().unwrap()
}

pub fn joined<S: Send + 'static, T: Default + Send + 'static>(
    pool: &Executor,
    width: NonZeroUsize,
    plan: Plan<S, Vec<u8>>,
    paint: impl FnOnce(&S, &Region, &mut [u8], &mut Parallelism) -> Result<T, PainterError>
    + Send
    + 'static,
) -> (Drawn<Revision<S>, Vec<u8>>, T) {
    if plan.repair().is_empty() {
        return (
            plan.issue::<PainterError>(|_, _, _| unreachable!())
                .map_err(|(_, e)| e)
                .unwrap(),
            T::default(),
        );
    }
    let mut graph = Graph::default();
    let mut result = graph.add_parallel_owned(&[], width, move |_, workers| {
        let mut stats = None;
        let drawn = plan
            .issue(|s, r, b| {
                stats = Some(paint(s, r, b, workers)?);
                Ok::<_, PainterError>(())
            })
            .map_err(|(_, e)| e)
            .unwrap();
        Ok((drawn, stats.expect("nonempty repair")))
    });
    pool.submit(graph, Priority::Foreground, || {})
        .unwrap()
        .wait()
        .unwrap();
    result.take().unwrap().unwrap()
}
