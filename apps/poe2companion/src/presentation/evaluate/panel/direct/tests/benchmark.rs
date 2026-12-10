use super::*;
use serde_json::{Value, json};
use std::{fs, process::Command};

const PATHS: [&str; 2] = ["direct", "ready"];

#[cfg(feature = "issue-census")]
#[test]
#[ignore = "untimed comparison of issued product dependencies"]
fn frame_lab_evaluate_opportunity_index() {
    let mut rows = vec![];
    for pct in [100, 120] {
        let counts = retinue_render::ink::census::opportunities::compare(|| {
            block("rotate-source", pct);
        });
        rows.push(json!({"scale_pct":pct,"counts":counts}));
    }
    let dir = std::path::PathBuf::from(std::env::var_os("FRAME_LAB_REPORT_DIR").unwrap());
    fs::write(
        dir.join("evaluate-opportunities.json"),
        serde_json::to_vec(&rows).unwrap(),
    )
    .unwrap();
}

fn block(label: &str, percent: u32) -> Value {
    let native_control = label == "issue-native";
    let profile = label == "physical-profile";
    let (path, width) = match label {
        "issue-1" => ("rotate-replay", NonZeroUsize::MIN),
        "issue-2" => ("rotate-replay", NonZeroUsize::new(2).unwrap()),
        "issue-4" => ("rotate-replay", NonZeroUsize::new(4).unwrap()),
        "issue-native" => ("rotate-replay", NonZeroUsize::new(4).unwrap()),
        "products-direct" | "products-largest" | "products-index" | "products-index-1m"
        | "products-index-32m" | "physical-profile" => {
            ("rotate-source", NonZeroUsize::new(4).unwrap())
        }
        _ => (label, NonZeroUsize::new(4).unwrap()),
    };
    if matches!(
        path,
        "source-full" | "source-repair" | "rotate-replay" | "rotate-source"
    ) {
        let mut repaired = Vec::new();
        let mut copied = Vec::new();
        let mut cleared = Vec::new();
        let mut physical = Vec::new();
        let rotating = path.starts_with("rotate-");
        let mut indexed = label.starts_with("products-index").then(|| {
            let mib = match label {
                "products-index-1m" => 1,
                "products-index-32m" => 32,
                _ => 2,
            };
            Box::new(retinue_frame::sections::IsolationProducts::new(
                mib * 1024 * 1024,
                NonZeroUsize::new(256).unwrap(),
            ))
        });
        let mut report = measure_trace(label, percent, |render| {
            let size = render.size;
            let mut art = PanelArtwork::new().unwrap();
            art.preview_time = Some(1791885600);
            let mut state = Direct::default();
            let pool = Executor::new(Limits {
                participants: NonZeroUsize::new(4).unwrap(),
                tasks: 8,
            });
            let mut surface = RepairSurface::<Arc<Page>>::new(8);
            let mut backings: Vec<_> = (0..if rotating { 3 } else { 1 })
                .map(|_| Some(surface.target(vec![0; size.0 as usize * size.1 as usize * 4])))
                .collect();
            let mut serial = 0usize;
            let mut advice = Advice::new(2 * 1024 * 1024);
            let repaired = &mut repaired;
            let copied = &mut copied;
            let cleared = &mut cleared;
            let physical = &mut physical;
            let indexed = &mut indexed;
            move |model, input, now| {
                let page = if model.visible {
                    state
                        .resolve(
                            &mut art,
                            render,
                            model,
                            input,
                            now,
                            surface.accepted().map(Arc::as_ref),
                        )
                        .unwrap()
                } else {
                    state.dismiss(&mut art)
                };
                let pick = if label == "products-direct" || indexed.is_some() {
                    Selection::default()
                } else {
                    advice.choose(&page.sections)
                };
                let epoch = surface.frame(Arc::new(page), size, |old, new| {
                    if path == "source-full" {
                        Damage::Full
                    } else {
                        old.sections.changes(&new.sections)
                    }
                });
                let slot = serial % backings.len();
                let prior = (serial + backings.len() - 1) % backings.len();
                serial += 1;
                let plan = surface.plan(backings[slot].take().unwrap(), epoch);
                let area = plan.repair().area();
                let partial = area < u64::from(size.0) * u64::from(size.1);
                let prepared = Instant::now();
                let (drawn, stats) = if rotating {
                    let source = if path == "rotate-source" {
                        backings[prior].take()
                    } else {
                        None
                    };
                    let (d, source, traffic, (stats, phases), returned) =
                        retinue_frame::control::joined_output_with(
                            &pool,
                            width,
                            plan,
                            source,
                            None,
                            indexed.take(),
                            move |p, region, buf, workers, products| {
                                #[cfg(feature = "issue-census")]
                                retinue_render::ink::census::destination(buf);
                                let partial = region.area() < u64::from(size.0) * u64::from(size.1);
                                use retinue_frame::sections::IssueExecutor;
                                let executor = if native_control {
                                    IssueExecutor::NativeControl(
                                        std::num::NonZeroU32::new(4).unwrap(),
                                    )
                                } else {
                                    IssueExecutor::Cooperative(workers)
                                };
                                let damage = partial.then_some(region);
                                if profile {
                                    let start = Instant::now();
                                    let issue = p.sections.prepare_target(size, &pick, damage);
                                    let prepared = Instant::now();
                                    let result = issue(buf, executor)?;
                                    return Ok((
                                        result,
                                        Some([
                                            (prepared - start).as_nanos() as u64,
                                            prepared.elapsed().as_nanos() as u64,
                                        ]),
                                    ));
                                }
                                let result = if let Some(available) = products {
                                    p.sections
                                        .issue_indexed(buf, size, executor, available, damage)
                                } else {
                                    p.sections.issue_on(buf, size, executor, &pick, damage)
                                }?;
                                Ok((result, None))
                            },
                        );
                    *indexed = returned;
                    if profile {
                        physical.push(phases);
                    }
                    if path == "rotate-source" {
                        backings[prior] = source;
                    }
                    repaired.push(traffic.painted);
                    copied.push(traffic.copied);
                    (d, stats)
                } else {
                    repaired.push(area);
                    joined(&pool, width, plan, move |p, region, buf, workers| {
                        p.sections.issue_target(
                            buf,
                            size,
                            workers,
                            &pick,
                            partial.then_some(region),
                        )
                    })
                };
                let (t, ok) = surface.submit(drawn, |_, _, _| Ok::<_, ()>(()));
                ok.unwrap();
                backings[slot] = Some(t);
                #[cfg(feature = "issue-census")]
                retinue_render::ink::census::opportunities::accepted();
                cleared.push(stats.cleared_pixels);
                (prepared, stats.isolated, stats.ready, stats.scratch_pixels)
            }
        });
        if let Some(products) = indexed {
            report["retained_product_bytes"] = json!(products.retained_bytes());
            let (evicted, denied) = products.pressure();
            report["product_evictions"] = json!(evicted);
            report["oversize_demands"] = json!(denied);
            let (versions, variants) = products.resident_versions_and_variants();
            report["resident_ink_versions"] = json!(versions);
            report["resident_crop_variants"] = json!(variants);
        }
        report["issue_participants"] = json!(width.get());
        if profile {
            report["physical_ns"] = json!(physical);
        }
        report["repair_pixels"] = json!(repaired);
        report["cleared_pixels"] = json!(cleared);
        if rotating {
            report["copied_pixels"] = json!(copied);
        }
        return report;
    }
    assert!(matches!(path, "direct" | "ready"));
    measure_trace(path, percent, |render| {
        let size = render.size;
        let width = NonZeroUsize::new(4).unwrap();
        let mut art = PanelArtwork::new().unwrap();
        art.preview_time = Some(1791885600);
        let mut state = Direct::default();
        let pool = Executor::new(Limits {
            participants: width,
            tasks: 8,
        });
        let mut surface = Surface::<Arc<Page>>::default();
        let mut target = Some(surface.target(vec![0; size.0 as usize * size.1 as usize * 4]));
        let mut advice = Advice::new(2 * 1024 * 1024);
        move |model, input, now| {
            let page = if model.visible {
                state
                    .resolve(
                        &mut art,
                        render,
                        model,
                        input,
                        now,
                        surface.accepted().map(|f| f.scene().as_ref()),
                    )
                    .unwrap()
            } else {
                state.dismiss(&mut art)
            };
            let pick = if path == "ready" {
                advice.choose(&page.sections)
            } else {
                Selection::default()
            };
            let epoch = surface.frame(Arc::new(page));
            let prepared = Instant::now();
            let (issued, stats) = draw(&pool, width, target.take().unwrap(), epoch, size, pick);
            let (back, ok) = surface.submit(issued, |_, _| Ok::<_, ()>(()));
            ok.unwrap();
            target = Some(back);
            (prepared, stats.isolated, stats.ready, stats.scratch_pixels)
        }
    })
}

#[test]
#[ignore = "whole authored Evaluate comparison; make bench-frame-lab-evaluate"]
fn frame_lab_evaluate_authored_benchmark() {
    matrix(PATHS, "frame_lab_evaluate_authored_benchmark");
}
#[test]
#[ignore = "paired authored full and producer repair on the same backing"]
fn frame_lab_evaluate_source_benchmark() {
    matrix(
        ["source-full", "source-repair"],
        "frame_lab_evaluate_source_benchmark",
    );
}
#[test]
#[ignore = "whole authored Evaluate with three rotating backings"]
fn frame_lab_evaluate_rotated_benchmark() {
    matrix(
        ["rotate-replay", "rotate-source"],
        "frame_lab_evaluate_rotated_benchmark",
    );
}
#[test]
#[ignore = "same required products, compare no retention, largest and demand index"]
fn frame_lab_evaluate_required_products() {
    matrix(
        ["products-direct", "products-largest", "products-index"],
        "frame_lab_evaluate_required_products",
    );
}
#[test]
#[ignore = "separate physical planning and CPU execution; no shipping timers"]
fn frame_lab_evaluate_physical_phases() {
    let mut blocks = vec![];
    for round in 0..6 {
        let scales = if round % 2 == 0 {
            [100, 120]
        } else {
            [120, 100]
        };
        for scale in scales {
            blocks.push(block("physical-profile", scale));
        }
    }
    fs::write(std::env::var_os("FRAME_LAB_REPORT").unwrap(),
        serde_json::to_vec(&json!({"physical_columns":["compile_and_bind_ns","native_issue_through_completion_ns"],
            "physical_scope":"After backing repair/transfer and before host acceptance. Null means no raster pass. Three rotating CPU buffers, four cooperative participants, repeated in-process traces.",
            "blocks":blocks})).unwrap()).unwrap();
}
#[test]
#[ignore = "same trace and demand index; isolate the effect of retention pressure"]
fn frame_lab_evaluate_product_pressure() {
    matrix(
        ["products-index-1m", "products-index", "products-index-32m"],
        "frame_lab_evaluate_product_pressure",
    );
}
#[test]
#[ignore = "same rotating targets and pool; vary only admitted issue width"]
fn frame_lab_evaluate_issue_width_benchmark() {
    matrix(
        ["issue-1", "issue-2", "issue-4"],
        "frame_lab_evaluate_issue_width_benchmark",
    );
}
#[test]
#[ignore = "same pixel operations, compare two executors on the same replay"]
fn frame_lab_evaluate_issue_owner_benchmark() {
    matrix(
        ["issue-4", "issue-native"],
        "frame_lab_evaluate_issue_owner_benchmark",
    );
}
#[cfg(feature = "issue-census")]
#[test]
#[ignore = "untimed census, one fresh process per renderer and scale"]
fn frame_lab_evaluate_issue_census() {
    let temp = tempfile::tempdir().unwrap();
    let dst = temp.path().join("block.json");
    let mut blocks = Vec::new();
    for pct in [100, 120] {
        for (path, test) in [
            ("rotate-source", "frame_lab_evaluate_rotated_benchmark"),
            ("rotate-replay", "frame_lab_evaluate_rotated_benchmark"),
        ] {
            let output = Command::new(std::env::current_exe().unwrap())
                .args([test, "--ignored", "--test-threads=1"])
                .env("FRAME_LAB_COUNT_ISSUES", "1")
                .env("FRAME_LAB_EVALUATE_BLOCK", path)
                .env("FRAME_LAB_SCALE", pct.to_string())
                .env("FRAME_LAB_BLOCK_FILE", &dst)
                .output()
                .unwrap();
            assert!(
                output.status.success(),
                "{}{}",
                String::from_utf8_lossy(&output.stdout),
                String::from_utf8_lossy(&output.stderr)
            );
            let b: Value = serde_json::from_slice(&fs::read(&dst).unwrap()).unwrap();
            assert_eq!(b["path"], path);
            let frames = b["frames"].as_array().unwrap();
            assert_eq!(frames.len(), trace(true).len());
            assert!(frames.iter().any(|f| {
                f["native"]["destination"]["glyph run"]
                    .as_u64()
                    .unwrap_or(0)
                    > 0
            }));
            if path == "rotate-replay" {
                for (frame, clear) in frames.iter().zip(b["cleared_pixels"].as_array().unwrap()) {
                    assert_eq!(
                        frame["native"]["destination"]["clear_pixels"]
                            .as_u64()
                            .unwrap_or(0),
                        clear.as_u64().unwrap(),
                        "{}",
                        frame["event"]
                    );
                }
            }
            blocks.push(b);
        }
    }
    fs::write(std::env::var_os("FRAME_LAB_REPORT").unwrap(),serde_json::to_vec(&json!({
        "workload":"evaluate-native-issue-census-v1","size":[1100,800],"buffers":3,
        "counts":"successful bridge calls by destination; clear_pixels includes repeated clears, not total raster writes",
        "blocks":blocks
    })).unwrap()).unwrap();
}

fn matrix<const N: usize>(paths: [&str; N], test: &str) {
    const CHILD: &str = "FRAME_LAB_EVALUATE_BLOCK";
    if let Ok(path) = std::env::var(CHILD) {
        let pct = std::env::var("FRAME_LAB_SCALE").unwrap().parse().unwrap();
        let dst = std::env::var_os("FRAME_LAB_BLOCK_FILE").unwrap();
        fs::write(dst, serde_json::to_vec(&block(&path, pct)).unwrap()).unwrap();
        return;
    }
    let path = std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT");
    let temp = tempfile::tempdir().unwrap();
    let executable = std::env::current_exe().unwrap();
    let mut blocks = Vec::new();
    for pct in [100, 120] {
        // Alternate both orders for two variants, or all permutations for three.
        let permutations: &[&[usize]] = match N {
            2 => &[&[0, 1], &[1, 0]],
            3 => &[
                &[0, 1, 2],
                &[1, 2, 0],
                &[2, 0, 1],
                &[2, 1, 0],
                &[1, 0, 2],
                &[0, 2, 1],
            ],
            _ => unreachable!(),
        };
        for (round, order) in permutations.iter().enumerate() {
            for &i in *order {
                let data = temp.path().join(format!("{pct}-{round}-{i}.json"));
                let status = Command::new(&executable)
                    .args([test, "--ignored", "--test-threads=1"])
                    .env(CHILD, paths[i])
                    .env("FRAME_LAB_SCALE", pct.to_string())
                    .env("FRAME_LAB_BLOCK_FILE", &data)
                    .status()
                    .unwrap();
                assert!(status.success());
                let mut block: Value = serde_json::from_slice(&fs::read(&data).unwrap()).unwrap();
                assert_eq!(block["path"], paths[i]);
                if paths[i].starts_with("rotate-") {
                    let areas = block["repair_pixels"]
                        .as_array()
                        .expect("rotating targets must report repair");
                    assert_eq!(areas.len(), trace(true).len());
                    // With a source, even a previously unused target can inherit accepted pixels.
                    let cold = if paths[i] == "rotate-replay" { 3 } else { 1 };
                    assert!(
                        areas
                            .iter()
                            .take(cold)
                            .all(|v| v.as_u64() == Some(1100 * 800))
                    );
                    assert!(areas.iter().any(|v| v.as_u64().unwrap() < 1100 * 800));
                }
                block["round"] = json!(round);
                blocks.push(block);
            }
        }
    }
    let (workload, buffers) = match paths[0] {
        "products-direct" => ("evaluate-required-products-v1", 3),
        "products-index-1m" => ("evaluate-product-pressure-v1", 3),
        "issue-4" => ("evaluate-issue-owner-v1", 3),
        "issue-1" => ("evaluate-issue-width-v1", 3),
        "rotate-replay" => ("evaluate-rotating-output-v2", 3),
        "source-full" => ("evaluate-source-issue-v2", 1),
        _ => ("evaluate-authored-full-repair-v1", 1),
    };
    let report = json!({
        "workload":workload, "size":[1100,800], "participants":4,"buffers":buffers,
        "presentation":"headless completed pixels, not scanout",
        "columns":["event","logical_ms","input_to_prepared_ns","input_to_complete_ns","isolations","ready_hits","scratch_pixels"],
        "blocks":blocks
    });
    fs::write(path, serde_json::to_vec(&report).unwrap()).unwrap();
}
