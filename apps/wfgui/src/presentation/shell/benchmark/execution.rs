use super::*;
use retinue_frame::surface::offscreen::Offscreen;
use retinue_render::{HostPolicy, RenderHost};
use retinue_ui::lowering::programs::Programs;
#[cfg(feature = "profiling")]
use retinue_ui::profiling::{Capture, Phase, Sample, Scope};
use std::{
    num::NonZeroUsize,
    sync::{Arc, mpsc},
};

#[allow(dead_code)]
#[path = "../../../../../../tools/benchmarks/support.rs"]
mod bench;

mod listing_phases;
#[cfg(feature = "geometry-census")]
mod solver_trace;

const SIZE: (u32, u32) = (2560, 1440);

#[derive(Clone, Copy, PartialEq)]
enum Mode {
    Inline,
    Desktop,
}

struct Run {
    shell: Shell,
    pixels: Vec<u8>,
    programs: Programs,
    target: Offscreen,
    phases: Vec<[u64; 7]>,
    offsets: Vec<u32>,
    wake: mpsc::Receiver<()>,
    layout_waits: usize,
    #[cfg(feature = "geometry-census")]
    geometry_samples: Vec<[usize; 6]>,
    #[cfg(feature = "geometry-census")]
    solver: solver_trace::Trace,
    #[cfg(feature = "profiling")]
    detail: Vec<Sample>,
}

impl Run {
    fn with_solver_trace<T>(&mut self, f: impl FnOnce(&mut Self) -> T) -> T {
        #[cfg(feature = "geometry-census")]
        if let Some(timed) = self.solver.timed {
            let (out, rows) = retinue_ui::scene::census::solver::capture(timed, || f(self));
            self.solver.last = rows;
            return out;
        }
        f(self)
    }
}

fn setup(page: Page, scale: f32, policy: HostPolicy, mode: Mode) -> Run {
    setup_with(page, scale, policy, mode, |shell| seed_fixture(shell, page))
}

fn setup_with(
    page: Page,
    scale: f32,
    policy: HostPolicy,
    mode: Mode,
    seed: impl FnOnce(&mut Shell),
) -> Run {
    let mut shell = Shell::new(Some(Snapshot::fixture()), scale).unwrap();
    let host = RenderHost::new(policy);
    shell.render_host = host.clone();
    shell.settings.set_render_host(host.clone());
    shell.composition.set_motion_enabled(false);
    seed(&mut shell);
    shell.resize(SIZE, 1.0).unwrap();
    shell.set_page(page);
    let (send, wake) = mpsc::channel();
    if mode == Mode::Desktop {
        let execution = retinue_ui::runtime::LayoutExecution::new(
            &host,
            Arc::new(move || {
                let _ = send.send(());
            }),
        );
        shell.pages.ui.set_layout_execution(execution.clone());
        shell.pages.rail.set_layout_execution(execution.clone());
        shell.foundry.set_layout_execution(execution);
    }
    Run {
        shell,
        pixels: vec![0; (SIZE.0 * SIZE.1 * 4) as usize],
        phases: Vec::new(),
        programs: Programs::default(),
        target: Offscreen {
            size: SIZE,
            background: BACKGROUND,
            products: Default::default(),
        },
        offsets: Vec::new(),
        wake,
        layout_waits: 0,
        #[cfg(feature = "geometry-census")]
        geometry_samples: Vec::new(),
        #[cfg(feature = "geometry-census")]
        solver: solver_trace::Trace::configured(),
        #[cfg(feature = "profiling")]
        detail: Vec::new(),
    }
}

fn seed_fixture(shell: &mut Shell, page: Page) {
    shell.pages.fixture();
    if page == Page::Relics {
        let source = serde_json::to_value(&shell.pages.relics.items[0]).unwrap();
        let rows: Vec<_> = (0..300)
            .map(|index| {
                let mut row = source.clone();
                row["id"] = json!(format!("relic-{index}"));
                row["name"] = json!(format!("Lith {index:03}"));
                row["rewards"] = json!(
                    (0..6)
                        .map(|n| source["rewards"][n % 2].clone())
                        .collect::<Vec<_>>()
                );
                row
            })
            .collect();
        shell
            .pages
            .relics
            .replace_fixture(json!({"items": rows}), &shell.pages.quotes);
    }
    shell.pages.activity = json!({});
    shell.foundry.update(crate::data::foundry::fixture());
}

fn frame(run: &mut Run, scenario: &str, index: usize) {
    let started = Instant::now();
    #[cfg(feature = "profiling")]
    let capture = Capture::start();
    let shell = &mut run.shell;
    match scenario {
        "relic-scroll" => {
            let delta = if index % 60 < 30 { 24.0 } else { -24.0 };
            shell
                .pages
                .scroll_by(false, ScrollInput::pixels(delta, Instant::now()));
            shell.pages.tick(Instant::now());
            run.offsets.push(shell.pages.relics.offset);
        }
        "foundry-reflow" => {
            shell
                .resize((SIZE.0 - (index % 12) as u32 * 8, SIZE.1), 1.0)
                .unwrap();
        }
        "foundry-scroll" => {
            let delta = if index % 60 < 30 { 24.0 } else { -24.0 };
            shell
                .foundry
                .scroll_by(ScrollInput::pixels(delta, Instant::now()));
            shell.foundry.tick(Instant::now());
            run.offsets.push(shell.foundry.offset);
        }
        _ => (),
    }
    let mut update = started.elapsed();
    let mut layout_wait = Duration::ZERO;
    let deadline = Instant::now() + Duration::from_secs(10);
    loop {
        let poll = Instant::now();
        let pages = shell.pages.poll_layout();
        let foundry = shell.foundry.poll_layout();
        update += poll.elapsed();
        if pages && foundry {
            break;
        }
        run.layout_waits += 1;
        let wait = Instant::now();
        {
            #[cfg(feature = "profiling")]
            let _scope = Scope::enter(Phase::LayoutWait);
            run.wake
                .recv_timeout(deadline.saturating_duration_since(wait))
                .unwrap();
        }
        layout_wait += wait.elapsed();
    }
    let recording = Instant::now();
    shell.prepare_paint();
    let record = recording.elapsed();
    let resolve = Instant::now();
    let scene = run.programs.root(|db| shell.program(db)).unwrap();
    let resolved = resolve.elapsed();
    let host = shell.render_host();
    let lanes =
        NonZeroUsize::new(host.task_threads(bench::render_threads()).get() as usize).unwrap();
    let issue = Instant::now();
    run.target.products = shell.products.clone();
    run.target.size = shell.size;
    run.pixels
        .resize(shell.size.0 as usize * shell.size.1 as usize * 4, 0);
    run.pixels = run
        .target
        .draw(
            &scene,
            std::mem::take(&mut run.pixels),
            None,
            &host.executor(),
            lanes,
        )
        .unwrap();
    let issued = issue.elapsed();
    let publication = Instant::now();
    if let Some(accept) = shell.presentation_receipt() {
        accept();
    }
    let accepted = publication.elapsed();
    #[cfg(feature = "profiling")]
    let detail = capture.finish();
    let total = started.elapsed();
    #[cfg(feature = "profiling")]
    {
        assert_eq!(detail.phases_ns.iter().sum::<u64>(), detail.total_ns);
        run.detail.push(detail);
    }
    run.phases.push(
        [
            update,
            layout_wait,
            record,
            resolved,
            issued,
            accepted,
            total,
        ]
        .map(|n| n.as_nanos() as u64),
    );
}

fn verify(run: &mut Run) {
    if !run.offsets.is_empty() {
        assert!(
            run.offsets.windows(2).filter(|w| w[0] != w[1]).count() > run.offsets.len() / 2,
            "scroll benchmark must exercise moving content"
        );
    }
    let host = run.shell.render_host();
    let lanes =
        NonZeroUsize::new(host.task_threads(bench::render_threads()).get() as usize).unwrap();
    let retained = run.programs.root(|db| run.shell.program(db)).unwrap();
    let fresh = Programs::default()
        .root(|db| run.shell.program(db))
        .unwrap();
    let replay = |scene, products| {
        Offscreen {
            size: run.shell.size,
            background: BACKGROUND,
            products,
        }
        .draw(
            scene,
            vec![0; run.pixels.len()],
            None,
            &host.executor(),
            lanes,
        )
        .unwrap()
    };
    // Even a cold bank can share raster work inside the first issue.
    let uncached = retinue_frame::sections::SurfaceProducts::new(0, NonZeroUsize::MIN);
    let direct = replay(&retained, uncached.clone());
    let expected = replay(&fresh, uncached);
    let warm = replay(&retained, run.target.products.clone());
    let first_difference =
        |a: &[u8], b: &[u8]| a.iter().zip(b).position(|(a, b)| a.abs_diff(*b) > 1);
    assert_eq!(
        first_difference(&direct, &expected),
        None,
        "retained vs fresh direct replay"
    );
    // A product can become ready between the measured frame and its replay.
    // Accept a pixel from either rendering path, not a larger color tolerance.
    let matches = |a: &[u8], b: &[u8]| a.iter().zip(b).all(|(a, b)| a.abs_diff(*b) <= 1);
    assert_eq!(
        run.pixels
            .chunks_exact(4)
            .zip(expected.chunks_exact(4))
            .zip(warm.chunks_exact(4))
            .position(
                |((pixel, direct), sampled)| !matches(pixel, direct) && !matches(pixel, sampled)
            ),
        None,
        "measured pixel matches neither direct nor sampled replay"
    );
}

#[test]
#[ignore = "full shell preparation and native execution; make bench BENCH_SUITE=gui-execution"]
fn shell_execution_benchmark() {
    let mut cases = Vec::new();
    let mut modes = [("inline-layout", Mode::Inline), ("desktop", Mode::Desktop)];
    let run: usize = std::env::var("RETINUE_BENCH_RUN_INDEX")
        .unwrap_or_else(|_| "0".into())
        .parse()
        .unwrap();
    let mode_count = modes.len();
    modes.rotate_left(run % mode_count);
    for scale in crate::app::benchmark::scales(&[1.0, 1.2]) {
        for (scenario, page) in [
            ("foundry-repaint", Page::Foundry),
            ("foundry-reflow", Page::Foundry),
            ("foundry-scroll", Page::Foundry),
            ("relic-scroll", Page::Relics),
        ] {
            for (label, mode) in modes {
                let name = format!("{scenario}-{label}");
                if !bench::selected(&name) {
                    continue;
                }
                cases.push(bench::measure_with_warmup(
                    &name,
                    SIZE,
                    scale as f32,
                    10,
                    || setup(page, scale as f32, HostPolicy {
                        threads: bench::render_threads().get(),
                        ..HostPolicy::desktop()
                    }, mode),
                    |run, index| {
                        #[cfg(not(feature = "geometry-census"))]
                        frame(run, scenario, index);
                        #[cfg(feature = "geometry-census")]
                        {
                            let (_, c) = retinue_ui::scene::census::measure(|| run.with_solver_trace(|r| frame(r, scenario, index)));
                            run.solver.record(scenario);
                            run.geometry_samples.push([c.world_resolves, c.restored_slots, c.paint_placements,
                                c.bounds_calls, c.bounds_keys.len(), c.slice_requests]);
                        }
                    },
                    |run| {
                        #[cfg(feature = "product-census")]
                        let [produced, produced_bytes, imported, imported_bytes, imports] = run.target.products.census();
                        verify(run);
                        if mode == Mode::Desktop && scenario == "foundry-reflow" {
                            assert!(run.layout_waits > 0, "must exercise queued layout");
                        }
                        let mut phases = serde_json::Map::new();
                        for (column, name) in
                            ["update", "layout_wait", "record", "resolve_program", "issue_through_fence", "accept_input", "total"].iter().enumerate()
                        {
                            let values: Vec<_> =
                                run.phases.iter().skip(11).map(|n| n[column]).collect();
                            phases.insert((*name).into(), json!(values));
                        }
                        let resources = json!({"phases_ns": phases,
                            "layout_waits": run.layout_waits,
                            "render_threads": run.shell.render_host().task_threads(bench::render_threads()).get()});
                        #[cfg(feature = "product-census")]
                        let resources = {
                            let mut resources = resources;
                            resources["product_census"] = json!({ "produced": produced, "produced_bytes": produced_bytes,
                                "ever_imported": imported, "ever_imported_bytes": imported_bytes, "imports": imports });
                            resources
                        };
                        #[cfg(feature = "geometry-census")]
                        let resources = {
                            let mut resources = resources;
                            run.solver.attach(&mut resources, 11);
                            resources["geometry_census"] = json!({
                                "columns": ["world_resolves", "restored_slots", "paint_placements",
                                    "bounds_calls", "distinct_bounds_keys", "slice_requests"],
                                "rows": &run.geometry_samples[11..],
                            });
                            resources
                        };
                        #[cfg(feature = "profiling")]
                        let resources = {
                            let mut resources = resources;
                            let mut exclusive = serde_json::Map::new();
                            for (column, name) in retinue_ui::profiling::NAMES.iter().enumerate() {
                                let values: Vec<_> = run.detail.iter().skip(11)
                                    .map(|sample| sample.phases_ns[column]).collect();
                                exclusive.insert((*name).into(), json!(values));
                            }
                            exclusive.insert("total".into(), json!(run.detail.iter().skip(11)
                                .map(|sample| sample.total_ns).collect::<Vec<_>>()));
                            resources["owner_exclusive_ns"] = json!(exclusive);
                            #[cfg(feature = "layout-profiling")]
                            {
                                let mut phases = serde_json::Map::new();
                                for (i, name) in retinue_ui::profiling::layout::PHASES.iter().enumerate() {
                                    phases.insert((*name).into(), json!(run.detail.iter().skip(11)
                                        .map(|s| s.layout.ns[i]).collect::<Vec<_>>()));
                                }
                                resources["layout_job_ns"] = json!(phases);
                                resources["work_counts"] = json!({
                                    "layout_jobs": run.detail.iter().skip(11).map(|s| s.layout.jobs).collect::<Vec<_>>(),
                                    "layout_granted": run.detail.iter().skip(11).map(|s| s.layout.granted).collect::<Vec<_>>(),
                                    "layout_batched_grants": run.detail.iter().skip(11).map(|s| s.layout.batched_grants).collect::<Vec<_>>(),
                                    "layout_groups": run.detail.iter().skip(11).map(|s| s.layout.groups).collect::<Vec<_>>(),
                                    "layout_slots": run.detail.iter().skip(11).map(|s| s.layout.slots).collect::<Vec<_>>(),
                                    "layout_computations": run.detail.iter().skip(11).map(|s| s.layout.computed).collect::<Vec<_>>(),
                                });
                            }
                            #[cfg(feature = "ir-profiling")]
                            {
                                let mut phases = serde_json::Map::new();
                                let mut counts = serde_json::Map::new();
                                for (i, name) in retinue_ui::profiling::IR_NAMES.iter().enumerate() {
                                    phases.insert((*name).into(), json!(run.detail.iter().skip(11)
                                        .map(|s| s.ir.ns[i]).collect::<Vec<_>>()));
                                    counts.insert(format!("ir_{name}"), json!(run.detail.iter().skip(11)
                                        .map(|s| s.ir.calls[i]).collect::<Vec<_>>()));
                                }
                                resources["owner_ir_ns"] = json!(phases);
                                if let Some(existing) = resources["work_counts"].as_object_mut() {
                                    existing.extend(counts);
                                } else {
                                    resources["work_counts"] = json!(counts);
                                }
                            }
                            resources
                        };
                        resources
                    },
                ));
            }
        }
    }
    bench::report_with_scope(
        "gui-execution",
        cases,
        "Full fixture redraws through the production frame graph, no compositor or remote artwork. Both cases use the same cooperative raster path. Only layout execution differs. Issue includes graph compilation, admission, raster and waiting for the native fence. accept_input captures and applies the receipt after that fence; it excludes compositor latency.",
    );
}

#[test]
fn queued_shell_layout_matches_inline_frames() {
    for (scenario, page) in [
        ("foundry-reflow", Page::Foundry),
        ("foundry-scroll", Page::Foundry),
        ("relic-scroll", Page::Relics),
    ] {
        let policy = HostPolicy {
            threads: 2,
            ..HostPolicy::desktop()
        };
        let mut inline = setup(page, 1.2, policy, Mode::Inline);
        let mut queued = setup(page, 1.2, policy, Mode::Desktop);
        for index in 0..4 {
            frame(&mut inline, scenario, index);
            frame(&mut queued, scenario, index);
            let differences: Vec<_> = inline
                .pixels
                .chunks_exact(4)
                .zip(queued.pixels.chunks_exact(4))
                .enumerate()
                .filter(|(_, (a, b))| a != b)
                .map(|(i, (a, b))| ((i as u32 % SIZE.0, i as u32 / SIZE.0), a, b))
                .collect();
            assert!(
                differences.is_empty(),
                "{scenario}, frame {index}: {} differing pixels, first {:?}",
                differences.len(),
                &differences[..differences.len().min(8)]
            );
        }
    }
}
