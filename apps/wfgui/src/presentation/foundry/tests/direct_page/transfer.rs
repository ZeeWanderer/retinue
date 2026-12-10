type Sample = (&'static str, u64, u64, u64, u64, u64);
use super::*;
use retinue_frame::control::{CopyMode, OutputPoint, observed_output};
mod phases;
use phases::{Mark, Probe};

#[cfg(feature = "issue-census")]
#[test]
#[ignore = "untimed comparison of issued product dependencies"]
fn frame_lab_foundry_opportunity_index() {
    let mut rows = vec![];
    for pct in [100, 120] {
        for transfer in [false, true] {
            let counts = retinue_render::ink::census::opportunities::compare(|| {
                run(pct as f32 / 100., transfer, true, false);
            });
            rows.push(serde_json::json!({"transfer":transfer,"scale_pct":pct,"counts":counts}));
        }
    }
    let dir = std::path::PathBuf::from(std::env::var_os("FRAME_LAB_REPORT_DIR").unwrap());
    std::fs::write(
        dir.join("foundry-opportunities.json"),
        serde_json::to_vec(&rows).unwrap(),
    )
    .unwrap();
}

fn run(scale: f32, transfer: bool, local_ink: bool, verify: bool) -> Vec<Sample> {
    measured(scale, transfer, local_ink, verify, || {})
}
fn measured(
    scale: f32,
    transfer: bool,
    local_ink: bool,
    verify: bool,
    done: impl FnOnce(),
) -> Vec<Sample> {
    measured_with(
        scale,
        transfer.then_some(CopyMode::Serial),
        local_ink,
        verify,
        done,
        |_, _, _, _: ()| {},
    )
}
fn measured_with<P: Probe>(
    scale: f32,
    copy: Option<CopyMode>,
    local_ink: bool,
    verify: bool,
    done: impl FnOnce(),
    record: impl FnMut(&str, Instant, Instant, P),
) -> Vec<Sample> {
    let view = Foundry::new(Default::default()).unwrap();
    run_trace(
        view,
        &STEPS,
        copy,
        local_ink,
        verify,
        done,
        record,
        |view, step, surface| {
            apply_with(view, step, scale, |v, p| {
                let a = surface.accepted().unwrap();
                v.pointer_moved(p, a.hit(v, v.pointer), a.hit(v, p))
            });
        },
    )
}

fn run_trace<P: Probe>(
    mut view: Foundry,
    steps: &[&'static str],
    copy: Option<CopyMode>,
    local_ink: bool,
    verify: bool,
    done: impl FnOnce(),
    mut record: impl FnMut(&str, Instant, Instant, P),
    mut apply: impl FnMut(&mut Foundry, &'static str, &RepairSurface<Arc<Page>>),
) -> Vec<Sample> {
    let lanes = NonZeroUsize::new(4).unwrap();
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 8,
    });
    let mut program = Program::default();
    let mut surface = RepairSurface::<Arc<Page>>::new(8);
    let mut buffers = [None, None, None];
    let mut last_size = (0, 0);
    let mut rows = vec![];
    for (i, &step) in steps.iter().enumerate() {
        let start = std::time::Instant::now();
        apply(&mut view, step, &surface);
        let size = view.size;
        if size != last_size {
            buffers = [None, None, None];
            last_size = size;
        }
        let slot = i % 3;
        let prior = (i + 2) % 3;
        let target = buffers[slot]
            .take()
            .unwrap_or_else(|| surface.target(vec![0x91; size.0 as usize * size.1 as usize * 4]));
        let page = program.resolve(&view).0;
        let fresh = verify.then(|| {
            let mut bytes = vec![0; size.0 as usize * size.1 as usize * 4];
            let mut p = Painter::new(&mut bytes, size.0, size.1).unwrap();
            page.paint(&mut p);
            p.finish().unwrap();
            bytes
        });
        let frame = surface.frame(Arc::new(page), size, |a, b| a.changes_with(b, local_ink));
        let source = copy.and_then(|_| buffers[prior].take());
        let offer = source
            .as_ref()
            .and_then(|_| surface.offer(&frame, |a, b| a.translated(b)));
        let plan = surface.plan(target, frame);
        let planned = Instant::now();
        let (drawn, source, traffic, (), mut probe) = observed_output(
            &pool,
            lanes,
            plan,
            source,
            offer,
            copy.unwrap_or(CopyMode::Serial),
            P::default(),
            |p, step| {
                p.mark(match step {
                    OutputPoint::WorkerStart => Mark::WorkerStart,
                    OutputPoint::CopyStart => Mark::CopyStart,
                    OutputPoint::WorkerEnd => Mark::WorkerEnd,
                })
            },
            move |page, r, bytes, workers, probe| {
                probe.mark(Mark::PaintStart);
                let mut p = Painter::hosted(bytes, size.0, size.1, workers)?;
                p.repair(r);
                probe.mark(Mark::ReplayStart);
                page.replay(&mut p, Some(r));
                probe.mark(Mark::FinishStart);
                p.finish()?;
                probe.mark(Mark::Finished);
                Ok(())
            },
        );
        probe.mark(Mark::Returned);
        if copy.is_some() {
            buffers[prior] = source;
        }
        let (target, result) = surface.submit(drawn, |_, _, _| Ok::<(), ()>(()));
        result.unwrap();
        #[cfg(feature = "issue-census")]
        retinue_render::ink::census::opportunities::accepted();
        let accepted = Instant::now();
        rows.push((
            step,
            (planned - start).as_nanos() as u64,
            (accepted - start).as_nanos() as u64,
            traffic.copied,
            traffic.painted,
            traffic.shifted,
        ));
        record(step, planned, accepted, probe);
        if let Some(fresh) = fresh {
            retinue_frame::control::check_native_repair(target.readable().unwrap().1, &fresh, step);
        }
        buffers[slot] = Some(target);
    }
    done();
    rows
}

#[test]
#[ignore = "single-process candidate comparison"]
fn desktop_foundry_candidate_block() {
    crate::presentation::frame_metrics::block(|path, scale, _, done| {
        let copy = match path {
            "transfer" => Some(CopyMode::Serial),
            "transfer-rows" => Some(CopyMode::SharedRows),
            "repair" => None,
            _ => panic!("unknown output path {path}"),
        };
        measured_with(scale, copy, true, false, done, |_, _, _, _: ()| {})
    });
}

#[test]
#[ignore = "asset delivery vs subsequent buffer exposure with identical backing ages"]
fn frame_lab_foundry_asset_cost() {
    let mut blocks = vec![];
    for scale in [1., 1.2] {
        for consumers in [0, 1, 8] {
            for round in 0..16 {
                let mut order = [(false, false), (true, false), (true, true), (false, true)];
                order.rotate_left(round % 4);
                if round / 4 % 2 == 1 {
                    order.reverse();
                }
                for (transfer, local) in order {
                    let mut resource = Some(super::super::frame_trace::image(scale));
                    let rows = run_trace(
                        asset::fixture(scale, consumers),
                        &["warm", "warm", "warm", "arrival", "exposure", "eviction"],
                        transfer.then_some(CopyMode::Serial),
                        local,
                        false,
                        || {},
                        |_, _, _, _: ()| {},
                        |v, event, _| match event {
                            "arrival" => {
                                v.accept_images(vec![resource.take().unwrap()], vec![]);
                            }
                            "eviction" => v.clear_images(),
                            _ => (),
                        },
                    );
                    blocks.push(serde_json::json!({"scale_pct":(scale*100.) as u32, "consumers":consumers, "round":round, "transfer":transfer, "local_ink":local, "samples":&rows[3..]}));
                }
            }
        }
    }
    std::fs::write(std::env::var_os("FRAME_LAB_REPORT").unwrap(),serde_json::to_vec(&serde_json::json!({
        "workload":"foundry-asset-consumers-v1","buffers":3,"participants":4,"columns":["event","planned_ns","completed_ns","copied_px","repair_px","shifted_px"],"blocks":blocks})).unwrap()).unwrap();
}
#[test]
fn frame_lab_foundry_accepted_output() {
    for scale in [1., 1.2] {
        let rows = run(scale, true, true, true);
        for step in ["idle", "translate", "admit", "return"] {
            let row = rows.iter().find(|r| r.0 == step).unwrap();
            assert!(row.3 > 0, "no copy at {scale}/{step}");
            if step != "idle" {
                assert!(row.5 > 0, "no translated pixels at {scale}/{step}");
            }
        }
    }
}

#[test]
fn frame_lab_foundry_partitioned_output_matches_fresh() {
    for scale in [1., 1.2] {
        for copy in [CopyMode::SharedRows, CopyMode::Serial] {
            // Each mode checks every backing against its own fresh draw inside the trace.
            let rows = measured_with(scale, Some(copy), true, true, || {}, |_, _, _, _: ()| {});
            assert_eq!(rows.iter().map(|r| r.0).collect::<Vec<_>>(), STEPS);
            assert!(rows.iter().any(|r| r.0 == "translate" && r.5 > 0));
        }
    }
}

#[test]
#[ignore = "whole-page rotated targets, ordered repair vs accepted-source transfer"]
fn frame_lab_foundry_rotated_benchmark() {
    let mut blocks = vec![];
    for scale in [1., 1.2] {
        for n in 0..24 {
            let mut order = ["repair", "transfer", "whole-card"];
            order.rotate_left(n % 3);
            if (n / 3) % 2 == 1 {
                order.reverse();
            }
            for path in order {
                let samples = run(scale, path != "repair", path != "whole-card", false);
                assert_eq!(samples.iter().map(|r| r.0).collect::<Vec<_>>(), STEPS);
                blocks.push(serde_json::json!({"round":n,"scale_pct":(scale*100.) as u32,"path":path,"samples":samples}));
            }
        }
    }
    std::fs::write(std::env::var_os("FRAME_LAB_REPORT").unwrap(),serde_json::to_vec(&serde_json::json!({
        "workload":"foundry-rotating-output-v2","buffers":3,"participants":4,"columns":["event","planned_ns","completed_ns","copied_px","repair_px","shifted_px"],"blocks":blocks})).unwrap()).unwrap();
}
