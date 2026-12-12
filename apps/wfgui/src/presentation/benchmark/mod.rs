use super::*;
use clap::Parser;
use rustix::{time::ClockId, time::clock_gettime};

mod scroll_phases;

impl Pages {
    pub(crate) fn residency_signal(&mut self, key: &str, value: Option<&str>) {
        let signal = Signal {
            key: key.into(),
            value: value.map(str::to_owned),
        };
        if key.starts_with("rail:") {
            self.rail_signal(signal);
        } else if key.starts_with("build:") {
            self.build_signal(signal);
        } else if key.starts_with("market:") {
            self.market_signal(signal);
        } else {
            self.listing_signal(signal);
        }
        self.dirty = true;
        self.layout();
    }
}

#[test]
#[ignore = "opt-in scroll benchmark; GUI_BENCH_LIVE=1 uses cached player data"]
fn relic_scroll_benchmark() {
    measure_relic_scroll(false);
}

#[test]
#[ignore = "eager-grid control for the historical Relics scroll trace"]
fn relic_scroll_eager_control() {
    measure_relic_scroll(true);
}

pub(super) fn relic_drag_points(
    track: Rect,
    frame: usize,
    frames: usize,
) -> impl Iterator<Item = (f64, f64)> {
    (0..8).map(move |event| {
        let t = (frame * 8 + event) as f64 / (frames * 8) as f64;
        let fraction = if t < 0.5 { t } else { 1.0 - t };
        (
            track.x as f64 + 3.0,
            track.y as f64 + 3.0 + fraction * (track.height as f64 - 32.0).max(1.0),
        )
    })
}

pub(super) fn listing_digest(pages: &Pages) -> String {
    use std::hash::Hasher;
    let mut digest = rustc_hash::FxHasher::default();
    digest.write(&serde_json::to_vec(&(&pages.relics.items, &pages.relics.visible)).unwrap());
    format!("{:016x}", digest.finish())
}

fn measure_relic_scroll(eager: bool) {
    let probe = scroll_phases::Probe::configured();
    let output = std::env::var("GUI_BENCH_OUTPUT").expect("set GUI_BENCH_OUTPUT");
    let live = std::env::var("GUI_BENCH_LIVE").is_ok_and(|v| v == "1");
    let threads = crate::app::benchmark::threads();
    let selected_scale = std::env::var("GUI_BENCH_SCALE")
        .ok()
        .map(|v| v.parse::<f32>().unwrap());
    assert!(
        selected_scale.is_none_or(|scale| [1.0, 1.25, 2.0].contains(&scale)),
        "GUI_BENCH_SCALE must be 1, 1.25 or 2"
    );
    let frames = std::env::var("GUI_BENCH_FRAMES").map_or(160, |v| v.parse::<usize>().unwrap());
    assert!(frames > 20);
    let cpu = || {
        let time = clock_gettime(ClockId::ProcessCPUTime);
        time.tv_sec as f64 * 1000.0 + time.tv_nsec as f64 / 1e6
    };
    let mut reports = Vec::new();
    for scale in [1.0, 1.25, 2.0] {
        if selected_scale.is_some_and(|selected| selected != scale) {
            continue;
        }
        let size = (2560, 1440);
        let mut args = vec!["wfgui".to_owned(), "--page".into(), "relics".into()];
        if !live {
            args.push("--fixture".into());
        }
        let args = crate::app::Args::parse_from(args);
        let mut shell = crate::presentation::shell::Shell::new(
            Some(crate::data::storage::Snapshot::fixture()),
            scale,
        )
        .unwrap();
        shell.resize(size, 1.0).unwrap();
        shell.pages.relics_view.eager_grid = eager;
        shell.set_page(Page::Relics);
        crate::app::prepare_capture(&mut shell, &args).unwrap();
        let host = shell.render_host();
        let lanes = std::num::NonZeroUsize::new(host.task_threads(threads).get() as usize).unwrap();
        let pool = host.executor();
        let pages = &mut shell.pages;
        if !live {
            let source = serde_json::to_value(&pages.relics.items[0]).unwrap();
            let rows: Vec<_> = (0..300)
                .map(|i| {
                    let mut row = source.clone();
                    row["id"] = json!(format!("relic-{i}"));
                    row["name"] = json!(format!("Lith {i:03}"));
                    row["rewards"] = json!(
                        (0..6)
                            .map(|j| source["rewards"][j % 2].clone())
                            .collect::<Vec<_>>()
                    );
                    row
                })
                .collect();
            pages
                .relics
                .replace_fixture(json!({"items": rows}), &pages.quotes);
            pages.dirty = true;
            pages.layout();
        }
        let width = pages.ui.size.0;
        let height = pages.ui.size.1;
        let mut pixels = vec![0u8; width as usize * height as usize * 4];
        let target = retinue_frame::surface::offscreen::Offscreen {
            size: (width, height),
            background: [0; 4],
            products: Default::default(),
        };
        let mut programs = retinue_ui::lowering::programs::Programs::default();
        let listing_digest = listing_digest(pages);
        for mode in ["wheel", "drag"] {
            pages.relics.scroll.to(0.0, false, Instant::now());
            pages.relics.tick(Instant::now());
            pages.dirty = true;
            pages.layout();
            let track = pages.ui.bounds("list:scroll").unwrap();
            if mode == "drag" {
                pages.pointer(false, (track.x as f64 + 3.0, track.y as f64 + 3.0));
                pages.button(false, true);
                pages.tick(Instant::now());
            }
            let mut samples = Vec::new();
            #[cfg(feature = "layout-profiling")]
            let mut text = crate::app::benchmark::ParagraphFrames::enabled();
            for frame in 0..frames {
                #[cfg(feature = "profiling")]
                let scene_start = pages.ui.view_profile().2;
                let before = (pages.relic_window(), pages.relics.offset);
                let process = cpu();
                #[cfg(all(feature = "geometry-census", feature = "profiling"))]
                crate::app::benchmark::entry_cost::recurring::start();
                let start = Instant::now();
                let mut phases = probe.as_ref().map(scroll_phases::Probe::start);
                if mode == "drag" {
                    for point in relic_drag_points(track, frame, frames) {
                        pages.pointer(false, point);
                    }
                } else {
                    let delta = if frame < frames / 2 { 5.0 } else { -5.0 };
                    pages.scroll_by(false, ScrollInput::pixels(delta, Instant::now()));
                }
                #[cfg(feature = "profiling")]
                let tick_start = Instant::now();
                if let Some(f) = &mut phases {
                    f.mark();
                }
                pages.tick(Instant::now());
                let updated = Instant::now();
                if let Some(f) = &mut phases {
                    f.mark();
                }
                #[cfg(all(feature = "geometry-census", feature = "profiling"))]
                let mount_work = crate::app::benchmark::entry_cost::recurring::finish();
                #[cfg(feature = "profiling")]
                let (view_stats, profile, scene, scene_stats) = pages.ui.view_profile();
                pages.ui.prepare_paint(&pages.media);
                if let Some(f) = &mut phases {
                    f.mark();
                }
                let program = programs.root(|db| pages.ui.program(db)).unwrap();
                if let Some(f) = &mut phases {
                    f.mark();
                }
                pixels = target.draw(&program, pixels, None, &pool, lanes).unwrap();
                if let Some(f) = &mut phases {
                    f.mark();
                }
                #[cfg(feature = "layout-profiling")]
                if let Some(text) = &mut text {
                    text.finish_frame();
                }
                if frame >= 20 {
                    let mut sample = json!({"update_ms":(updated-start).as_secs_f64()*1000.0,
                        "paint_ms":updated.elapsed().as_secs_f64()*1000.0,
                        "total_ms":start.elapsed().as_secs_f64()*1000.0,
                        "process_cpu_ms":cpu()-process});
                    let after = pages.relic_window();
                    if let Some(f) = phases {
                        sample["phase_ns"] = json!(f.finish());
                    }
                    #[cfg(all(feature = "geometry-census", feature = "profiling"))]
                    {
                        sample["mount_work"] = json!(mount_work);
                    }
                    sample["window"] = json!({"before":[before.0.start,before.0.end],
                        "after":[after.start,after.end],"offset_before":before.1,
                        "offset_after":pages.relics.offset});
                    #[cfg(feature = "profiling")]
                    {
                        sample["window"]["pointer_ms"] =
                            json!((tick_start - start).as_secs_f64() * 1000.0);
                        sample["window"]["tick_ms"] =
                            json!((updated - tick_start).as_secs_f64() * 1000.0);
                        sample["view"] = json!({"bodies":view_stats.bodies,
                            "mounted":view_stats.mounted,"unmounted":view_stats.unmounted,
                            "projected":view_stats.projected,
                            "existing_nodes_materialized":profile.existing_nodes_materialized,
                            "evaluation_ms":profile.evaluation.as_secs_f64()*1000.0,
                            "lowering_ms":profile.lowering.as_secs_f64()*1000.0,
                            "scene_ms":profile.scene.as_secs_f64()*1000.0,
                            "input_ms":profile.input.as_secs_f64()*1000.0,
                            "control_input_ms":pages.ui.input_profile.as_secs_f64()*1000.0,
                            "listing_sync_ms":pages.listing_profile[0].as_secs_f64()*1000.0,
                            "listing_project_ms":pages.listing_profile[1].as_secs_f64()*1000.0,
                            "listing_bind_ms":pages.listing_profile[2].as_secs_f64()*1000.0,
                            "reconcile_ms":(scene.reconcile - scene_start.reconcile).as_secs_f64()*1000.0,
                            "layout_ms":(scene.layout - scene_start.layout).as_secs_f64()*1000.0,
                            "projection_ms":(scene.projection - scene_start.projection).as_secs_f64()*1000.0,
                            "geometry_ms":(scene.geometry - scene_start.geometry).as_secs_f64()*1000.0,
                            "restoration_ms":(scene.restoration - scene_start.restoration).as_secs_f64()*1000.0,
                            "restored_records":scene.restored_records - scene_start.restored_records,
                            "recording_ms":(scene.recording - scene_start.recording).as_secs_f64()*1000.0,
                            "frame_ms":(scene.frame - scene_start.frame).as_secs_f64()*1000.0,
                            "nodes":scene_stats.nodes,"recordings":scene_stats.recordings,
                            "layout_computations":scene_stats.layout_computations});
                    }
                    samples.push(sample.take());
                }
            }
            pages.button(false, false);
            let mut summary = serde_json::Map::new();
            for metric in ["update_ms", "paint_ms", "total_ms", "process_cpu_ms"] {
                let mut values: Vec<_> = samples
                    .iter()
                    .map(|s| s[metric].as_f64().unwrap())
                    .collect();
                values.sort_by(f64::total_cmp);
                summary.insert(
                    metric.into(),
                    json!({"p50":values[values.len()/2],
                    "p95":values[(values.len()-1)*95/100], "max":values.last()}),
                );
            }
            reports.push(json!({"size":[width,height],"scale":scale,"mode":mode,"live":live,
                "grid_host":if eager {"eager-control"} else {"production"}, "listing_digest":listing_digest,
                "threads":threads.get(),"items":pages.relics.visible.len(),"summary":summary,"samples":samples}));
            if let Some(probe) = &probe {
                reports.last_mut().unwrap()["phase_schema"] = json!({
                    "stages":scroll_phases::STAGES,
                    "counters":["wall","owner_cpu","process_cpu","owner_runqueue"],
                    "owner_runqueue_available":probe.has_scheduler(),
                });
            }
            #[cfg(feature = "layout-profiling")]
            if let Some(text) = text {
                text.attach(reports.last_mut().unwrap());
            }
        }
    }
    std::fs::write(output, serde_json::to_vec_pretty(&reports).unwrap()).unwrap();
}
