use super::*;
const SIZE: (u32, u32) = (980, 620);
const FRAMES: usize = 80;
const WARM: usize = 16;

fn size(event: &str, i: usize) -> (u32, u32) {
    if event == "resize" && i % 2 == 1 {
        (680, SIZE.1)
    } else if event == "scroll" {
        (SIZE.0, 320)
    } else {
        SIZE
    }
}
fn point(scale: f32, i: usize) -> (u32, u32) {
    if i % 2 == 1 {
        (878, (153. * scale).round() as u32)
    } else {
        (4, 8)
    }
}
use retinue_frame::surface::repair::RepairSurface;
use retinue_render::damage::Damage;

#[cfg(feature = "issue-census")]
#[test]
#[ignore = "untimed comparison of issued product dependencies"]
fn frame_lab_settings_opportunity_index() {
    let mut rows = vec![];
    for pct in [100, 120] {
        for event in ["modal", "hover", "resize"] {
            let counts = retinue_render::ink::census::opportunities::compare(|| {
                run("repair", event, pct as f32 / 100., 3);
            });
            rows.push(serde_json::json!({"event":event,"scale_pct":pct,"counts":counts}));
        }
    }
    let dir = std::path::PathBuf::from(std::env::var_os("FRAME_LAB_REPORT_DIR").unwrap());
    std::fs::write(
        dir.join("settings-opportunities.json"),
        serde_json::to_vec(&rows).unwrap(),
    )
    .unwrap();
}

#[test]
#[ignore = "untimed attribution of the content beneath chrome and dialog"]
fn frame_lab_settings_leaf_edits() {
    let mut records = vec![];
    for scale in [1., 1.2] {
        let mut page = SettingsProgram::new(
            FontScope::default(),
            SIZE,
            scale,
            Data {
                storage: Snapshot::fixture(),
                ..Default::default()
            },
            0,
            None,
            Interaction::default(),
        );
        let mut prior = page.resolve().0.clone();
        for (event, width, modal) in [
            ("open-modal", 980, Some(Action::ClearSource)),
            ("close-modal", 980, None),
            ("resize", 680, None),
        ] {
            page.set_size((width, SIZE.1));
            page.set_modal(modal);
            let next = page.resolve().0.clone();
            let labels = |e: &Epoch| {
                e.content
                    .0
                    .elements
                    .iter()
                    .filter(|t| matches!(t, Element::Label(..)))
                    .count()
            };
            let mut counts = std::collections::BTreeMap::new();
            let mut leased = 0;
            // Neither a resize nor a modal changes the fixture's authored slot order.
            assert_eq!(
                prior.content.0.elements.len(),
                next.content.0.elements.len()
            );
            for (previous, e) in prior
                .content
                .0
                .elements
                .iter()
                .zip(&next.content.0.elements)
            {
                let Element::Label(b, l) = e else { continue };
                let Element::Label(a, k) = previous else {
                    panic!("label slot changed")
                };
                let status = {
                    let (x, y) = (k.runs.as_ref().unwrap(), l.runs.as_ref().unwrap());
                    leased += usize::from(Arc::ptr_eq(x, y));
                    if x.len() != y.len()
                        || k.ink != l.ink
                        || !x.iter().zip(y.iter()).all(|(i, j)| i.same_glyphs(j))
                    {
                        "different runs"
                    } else if a.x.round() != b.x.round() || a.y.round() != b.y.round() {
                        "same runs moved"
                    } else {
                        "same runs stationary"
                    }
                };
                *counts.entry(status).or_insert(0usize) += 1;
            }
            assert_eq!(counts.values().sum::<usize>(), labels(&next));
            if event != "resize" {
                assert!(prior.content == next.content);
            }
            records.push(serde_json::json!({"event":event,"scale":scale,"content_retained":prior.content==next.content,
                "chrome_retained":prior.chrome==next.chrome,"labels_before":labels(&prior),"labels_after":labels(&next),
                "local_content_labels":counts, "retained_native_labels":leased, "requested_pixels":prior.changes(&next).regions(next.window.size).area()}));
            prior = next;
        }
    }
    std::fs::write(
        std::env::var_os("FRAME_LAB_REPORT").unwrap(),
        serde_json::to_vec(&records).unwrap(),
    )
    .unwrap();
}

fn run(path: &str, event: &str, scale: f32, count: usize) -> Vec<[u64; 3]> {
    run_measured(path, event, scale, count, || {})
}
fn run_measured(
    path: &str,
    event: &str,
    scale: f32,
    count: usize,
    done: impl FnOnce(),
) -> Vec<[u64; 3]> {
    run_observed(path, event, scale, count, done, &mut OpenCosts::default())
}
#[derive(Default, serde::Serialize)]
struct OpenCosts {
    first_frame_ns: u64,
    through_first_accept_ns: u64,
    selected_bytes: usize,
    live_bytes: usize,
    hits: u64,
    misses: u64,
    sample_pixel_bytes: usize,
    sample_builds: usize,
    optional_batches: usize,
    reduced_width_frames: usize,
    after_accept_ns: u64,
}
fn run_observed(
    path: &str,
    event: &str,
    scale: f32,
    count: usize,
    done: impl FnOnce(),
    costs: &mut OpenCosts,
) -> Vec<[u64; 3]> {
    let begin = Instant::now();
    let faces = FontScope::default();
    if let Some(warm) = match path {
        "outlines-selected" => Some(0),
        "outlines-warm" => Some(1024 * 1024),
        _ => None,
    } {
        *faces.0.fonts.borrow_mut() = FontBindings::with_run_outlines(warm);
    }
    if path == "sampled-selected" {
        *faces.0.fonts.borrow_mut() = FontBindings::with_sampled_runs(1024 * 1024);
    }
    let mut optional = (path == "sampled-deferred").then(|| {
        let (fonts, jobs) = FontBindings::with_deferred_samples(1024 * 1024, 32);
        *faces.0.fonts.borrow_mut() = fonts;
        jobs
    });
    let fixture = Snapshot::fixture();
    let lanes = NonZeroUsize::new(4).unwrap();
    let capacity = (SIZE.0 * SIZE.1 * 4) as usize;
    let frame_size = |i| size(event, i);
    let pointer = |i| point(scale, i);
    let mut samples = Vec::with_capacity(FRAMES - WARM);
    {
        let pool = (path != "native-control").then(|| {
            Executor::new(Limits {
                participants: lanes,
                tasks: 8,
            })
        });
        let mut page = SettingsProgram::new(
            faces.clone(),
            SIZE,
            scale,
            Data {
                storage: fixture,
                ..Default::default()
            },
            0,
            None,
            Interaction::default(),
        );
        let mut surface = RepairSurface::<Epoch>::new(8);
        let mut buffers: Vec<_> = (0..count)
            .map(|_| Some(surface.target(vec![0; capacity])))
            .collect();
        for i in 0..FRAMES {
            let size = frame_size(i);
            let slot = i % count;
            let start = Instant::now();
            page.set_size(size);
            match event {
                "hover" => {
                    let (x, y) = pointer(i);
                    page.set_interaction(Interaction {
                        hover: surface.accepted().and_then(|f| f.hit(x, y)),
                        ..Default::default()
                    });
                }
                "scroll" => {
                    page.set_offset(if i % 2 == 1 { 28 } else { 0 });
                }
                "modal" => {
                    page.set_modal((i % 2 == 1).then_some(Action::ClearSource));
                    page.set_interaction(Interaction {
                        keyboard_focus: (i != 0).then_some(if i % 2 == 1 {
                            Action::Cancel
                        } else {
                            Action::ClearSource
                        }),
                        ..Default::default()
                    });
                }
                "resize" => (),
                _ => unreachable!(),
            }
            let frame = surface.frame(page.resolve().0.clone(), size, |a, b| {
                if path == "full" {
                    Damage::Full
                } else {
                    a.changes(b)
                }
            });
            let plan = surface.plan(buffers[slot].take().unwrap(), frame);
            let area = plan.repair().area();
            let prepared = Instant::now();
            let drawn = if path == "native-control" {
                plan.issue(|epoch, region, bytes| {
                    let (w, h) = size;
                    let mut p = Painter::with_threads(
                        &mut bytes[..(w * h * 4) as usize],
                        w,
                        h,
                        NonZeroU32::new(4).unwrap(),
                    )?;
                    p.repair(region);
                    p.clear();
                    epoch.paint(&mut p)?;
                    p.finish()
                })
                .map_err(|(_, err)| err)
                .expect("native control")
            } else if optional.is_some() {
                let pool = pool.as_ref().unwrap();
                let guard = pool.pause_background();
                let width = guard.available_width(lanes);
                costs.reduced_width_frames += usize::from(width < lanes);
                repair::draw(pool, width, plan)
            } else {
                repair::draw(pool.as_ref().unwrap(), lanes, plan)
            };
            let (back, ok) = surface.submit(drawn, |_, _, _| Ok::<_, ()>(()));
            ok.unwrap();
            #[cfg(feature = "issue-census")]
            retinue_render::ink::census::opportunities::accepted();
            buffers[slot] = Some(back);
            let end = Instant::now();
            if let Some(work) = optional.as_mut() {
                costs.optional_batches +=
                    usize::from(work.after_accept(pool.as_ref().unwrap(), NonZeroUsize::MIN));
                costs.after_accept_ns += end.elapsed().as_nanos() as u64;
            }
            if i == 0 {
                costs.first_frame_ns = (end - start).as_nanos() as u64;
                costs.through_first_accept_ns = (end - begin).as_nanos() as u64;
            }
            if i >= WARM {
                samples.push([
                    (prepared - start).as_nanos() as u64,
                    (end - start).as_nanos() as u64,
                    area,
                ]);
            }
        }
        if let Some(work) = &mut optional {
            work.finish_admitted();
        }
        done();
        if let Some(s) = faces.0.fonts.borrow().outline_stats() {
            costs.selected_bytes = s.retained_bytes;
            costs.live_bytes = s.live_bytes;
            costs.hits = s.hits;
            costs.misses = s.misses;
        }
        if let Some((bytes, builds)) = faces.0.fonts.borrow().sample_stats() {
            costs.sample_pixel_bytes = bytes;
            costs.sample_builds = builds;
        }
    }
    samples
}
#[test]
#[ignore = "single-process candidate comparison"]
fn desktop_settings_candidate_block() {
    crate::presentation::frame_metrics::block(|path, scale, event, done| {
        assert_eq!(path, "repair");
        run_measured(path, event, scale, 3, done)
    })
}
#[test]
#[ignore = "paired native source products, one process per path and scale"]
fn frame_lab_settings_outline_block() {
    crate::presentation::frame_metrics::block(|path, scale, event, done| {
        assert!(matches!(
            path,
            "repair"
                | "outlines-selected"
                | "outlines-warm"
                | "sampled-selected"
                | "sampled-deferred"
        ));
        let mut costs = OpenCosts::default();
        let warm = run_observed(path, event, scale, 3, done, &mut costs);
        if path.starts_with("sampled-") {
            assert!(costs.sample_pixel_bytes > 0 && costs.sample_builds > 0);
        } else if path != "repair" {
            assert!(
                costs.selected_bytes > 0 && costs.misses > 0,
                "no selected outlines"
            );
        }
        serde_json::json!({"warm": warm, "products": costs})
    })
}

#[test]
#[ignore = "paired headless Settings target repair; no compositor or scanout"]
fn frame_lab_settings_target_benchmark() {
    let file = std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT");
    let mut blocks = Vec::new();
    let paths = ["full", "repair", "native-control"];
    for scale in [1., 1.2] {
        for buffers in [1, 3] {
            for event in ["hover", "scroll", "modal", "resize"] {
                for round in 0..paths.len() {
                    for j in 0..paths.len() {
                        let path = paths[(round + j) % paths.len()];
                        let samples = run(path, event, scale, buffers);
                        blocks.push(serde_json::json!({ "scale":scale,"buffers":buffers,"event":event,"round":round,"path":path,"samples":samples }));
                    }
                }
            }
        }
    }
    let report = serde_json::json!({"workload":"settings-target-repair-v2","participants":4,"warmup":WARM,
        "size_px":SIZE,"scroll_size_px":[SIZE.0,320],"alternate_width_px":680,
        "columns":["input_through_plan_ns","input_through_accept_ns","repair_pixels"],"blocks":blocks});
    std::fs::write(file, serde_json::to_vec(&report).unwrap()).unwrap();
}
