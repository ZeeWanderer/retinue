use super::super::frame_control::{Replies, apply, measure_trace, sampled_hits, trace};
use super::*;
use retinue_frame::sections::{Advice, IssueStats, Selection};
use retinue_frame::surface::{Drawn, Frame as Epoch, Rejection, Surface, Target as Buffer};
use retinue_render::work::{Executor, Graph, Limits, Priority};
use std::{num::NonZeroUsize, path::PathBuf, sync::Arc};
mod benchmark;
mod coverage;
use retinue_frame::{control::joined, surface::repair::RepairSurface};

#[test]
fn frame_lab_evaluate_live_graph_accepts_input_only_after_finish_and_presentation() {
    let replies: Replies = serde_json::from_slice(include_bytes!(
        "../../../../../tests/fixtures/evaluate-reference.json"
    ))
    .unwrap();
    let mut art = PanelArtwork::new().unwrap();
    let mut live = Live::default();
    let mut model = EvaluateModel::new("Test".into());
    let mut input = Interaction::default();
    let size = (1100, 800);
    let frame = Frame {
        size,
        scale: 1.,
        zoom: 1.,
        phase: 0.4,
    };
    let lanes = NonZeroUsize::new(2).unwrap();
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 1,
    });
    let mut accepted = vec![];
    let start = Instant::now();
    let mut bytes = vec![0; size.0 as usize * size.1 as usize * 4];
    for (name, ms, event) in trace(false) {
        apply(event, &mut model, &mut input, &replies);
        if !model.visible {
            live.clear(&mut art);
            assert!(sampled_hits(size, |x, y| art.hit(x, y)).is_empty());
            continue;
        }
        let old_bounds = art.bounds;
        let old_regions = art.pointer_regions();
        let change = live
            .prepare(
                &mut art,
                frame,
                &model,
                &input,
                start + Duration::from_millis(ms),
            )
            .unwrap();
        let hit = |art: &PanelArtwork| sampled_hits(size, |x, y| art.hit(x, y));
        assert_eq!(hit(&art), accepted, "unpresented hit on {name}");
        assert_eq!(art.bounds, old_bounds, "unpresented drag bounds on {name}");
        assert_eq!(
            art.pointer_regions(),
            old_regions,
            "unpresented control geometry on {name}"
        );
        let wayland_regions = live.pointer_regions(&art);
        let next = sampled_hits(size, |x, y| {
            live.geometry
                .hits
                .iter()
                .rev()
                .find(|h| h.rect.contains(x, y))
                .map(|h| h.target)
        });
        let scene = live.scene().unwrap();
        let mut graph = Graph::default();
        let before = bytes.clone();
        let repair = change.regions(size);
        bytes = match scene.enqueue(
            &mut graph,
            bytes,
            size,
            Some(&repair),
            &Default::default(),
            lanes,
        ) {
            retinue_frame::sections::Target::Pending(mut out) => {
                let report = pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
                assert_eq!(report.failed, 0);
                out.take().unwrap().unwrap()
            }
            retinue_frame::sections::Target::Unchanged(same) => {
                assert!(live.has_pending_effects());
                same
            }
        };
        let mut full = vec![0; bytes.len()];
        scene
            .issue_on(
                &mut full,
                size,
                retinue_frame::sections::IssueExecutor::NativeControl(std::num::NonZeroU32::MIN),
                &Default::default(),
                None,
            )
            .unwrap();
        for (i, (a, b)) in bytes
            .chunks_exact(4)
            .zip(before.chunks_exact(4))
            .enumerate()
        {
            if a != b {
                let x = i as u32 % size.0;
                let y = i as u32 / size.0;
                assert!(
                    repair.intersects(Rect {
                        x,
                        y,
                        width: 1,
                        height: 1
                    }),
                    "{name}: undeclared write at {x},{y}"
                );
            }
        }
        retinue_frame::control::check_native_repair(&bytes, &full, name);
        assert_eq!(hit(&art), accepted, "raster completion published {name}");
        live.presented(&mut art);
        assert_eq!(art.pointer_regions(), wayland_regions);
        assert_eq!(hit(&art), next, "{name}");
        accepted = next;
    }
    assert!(!accepted.is_empty());
}

fn draw(
    pool: &Executor,
    lanes: NonZeroUsize,
    backing: Buffer<Vec<u8>>,
    epoch: Epoch<Arc<Page>>,
    size: (u32, u32),
    pick: Selection,
) -> (Drawn<Arc<Page>, Vec<u8>>, IssueStats) {
    let mut graph = Graph::default();
    let mut out = graph.add_parallel_owned(&[], lanes, move |_, workers| {
        let mut stats = IssueStats::default();
        let drawn = backing
            .draw(epoch, |page, _, buf| {
                stats = page.sections.issue(buf, size, workers, &pick)?;
                Ok::<_, retinue_render::painter::PainterError>(())
            })
            .map_err(|(_, e)| e)
            .unwrap();
        Ok((drawn, stats))
    });
    pool.submit(graph, Priority::Foreground, || {})
        .unwrap()
        .wait()
        .unwrap();
    out.take().unwrap().unwrap()
}
#[test]
fn frame_lab_evaluate_direct() {
    check(false, false, OutputControl::Replay);
}
#[test]
fn frame_lab_evaluate_ready_exit() {
    check(true, true, OutputControl::Replay);
}
#[test]
fn frame_lab_evaluate_motion_direct() {
    check(true, false, OutputControl::Replay);
}
#[test]
fn frame_lab_evaluate_accepted_output() {
    check(true, false, OutputControl::Transfer);
}
#[test]
fn frame_lab_evaluate_required_product_substitution() {
    check(true, false, OutputControl::Indexed);
}
#[test]
fn frame_lab_evaluate_native_issue_control() {
    check(true, true, OutputControl::Native);
}
#[derive(Clone, Copy, PartialEq)]
enum OutputControl {
    Replay,
    Transfer,
    Indexed,
    Native,
}
fn check(dense: bool, reuse: bool, control: OutputControl) {
    let lanes = NonZeroUsize::new(4).unwrap();
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 8,
    });
    let replies: Replies = serde_json::from_slice(include_bytes!(
        "../../../../../tests/fixtures/evaluate-reference.json"
    ))
    .unwrap();
    let trace = trace(dense);
    for (percent, scale) in [(100, 1.), (120, 1.2)] {
        let size = (1100, 800);
        let frame = Frame {
            size,
            scale,
            zoom: scale,
            phase: 0.,
        };
        let capture = std::env::var_os("RETINUE_FRAME_DIRECT_CAPTURE_DIR")
            .map(|r| PathBuf::from(r).join(format!("evaluate-{percent}")));
        if let Some(dir) = &capture {
            std::fs::create_dir_all(dir).unwrap();
        }
        let mut art = PanelArtwork::new().unwrap();
        art.preview_time = Some(1791885600);
        let mut candidate = direct::Direct::default();
        let mut surface = RepairSurface::<Arc<direct::Page>>::new(8);
        let mut targets = [0x69, 0xe4, 0x91]
            .map(|fill| Some(surface.target(vec![fill; size.0 as usize * size.1 as usize * 4])));
        let mut model = EvaluateModel::new("Forbidden Rites".into());
        let mut input = Interaction::default();
        let start = Instant::now();
        let mut last_hits = Vec::new();
        for (run, width) in [1, 4].into_iter().enumerate() {
            let width = NonZeroUsize::new(width).unwrap();
            const BUDGET: u64 = 2 * 1024 * 1024;
            let mut advice = Advice::new(BUDGET);
            let mut products = (control == OutputControl::Indexed).then(|| {
                Box::new(retinue_frame::sections::IsolationProducts::new(
                    BUDGET,
                    NonZeroUsize::new(256).unwrap(),
                ))
            });
            let mut prior = Selection::default();
            let (mut issued, mut finished, mut accepted, mut saved, mut isolated) = (0, 0, 0, 0, 0);
            let mut effects_only = 0;
            for &(name, ms, event) in &trace {
                apply(event, &mut model, &mut input, &replies);
                let now = start + Duration::from_millis(ms + 3000 * run as u64);
                let page = if model.visible {
                    let mut page = candidate
                        .resolve(
                            &mut art,
                            frame,
                            &model,
                            &input,
                            now,
                            surface.accepted().map(Arc::as_ref),
                        )
                        .unwrap();
                    page.hits.clone_from(&art.hits);
                    page
                } else {
                    candidate.dismiss(&mut art)
                };
                let displayed_hits = sampled_hits(size, |x, y| page.hit(x, y));
                let actions = retinue_frame::control::reachable_actions(&displayed_hits);
                assert_eq!(actions.contains("Close"), model.visible, "{name}: close");
                if matches!(name, "collapsed" | "drag" | "item-settled") {
                    assert!(actions.contains("Search"), "{name}: no search action");
                }
                if matches!(name, "expanded" | "replacement") {
                    assert!(actions.contains("Sort(Price)"), "{name}: no price sort");
                }
                let mut pick = Selection::default();
                if reuse {
                    advice.set_budget(if (1650..1800).contains(&ms) {
                        0
                    } else {
                        BUDGET
                    });
                    pick = advice.choose(&page.sections);
                    if ms == 1516 {
                        advice.set_budget(0);
                    } // Drop the receiver before native completion.
                    if ms == 1532 {
                        pick = prior.clone();
                    } // Earlier transition: only identical local ink and crop may hit.
                }
                let slot = accepted % targets.len();
                let epoch = surface.frame(Arc::new(page), size, |old, new| {
                    old.sections.changes(&new.sections)
                });
                let epoch = if control == OutputControl::Indexed {
                    match epoch.into_effects() {
                        Ok(effect) => {
                            surface
                                .submit_effects(effect, |page| {
                                    assert_eq!(
                                        sampled_hits(size, |x, y| page.hit(x, y)),
                                        displayed_hits
                                    );
                                    Ok::<_, ()>(())
                                })
                                .unwrap();
                            last_hits = displayed_hits;
                            effects_only += 1;
                            continue;
                        }
                        Err(pixel_update) => pixel_update,
                    }
                } else {
                    epoch
                };
                let mut backing = targets[slot].take().unwrap();
                let issue = |plan, selection: Selection| {
                    joined(
                        &pool,
                        width,
                        plan,
                        move |page: &Arc<direct::Page>, r, buf, workers| {
                            use retinue_frame::sections::IssueExecutor;
                            let executor = if control == OutputControl::Native {
                                IssueExecutor::NativeControl(
                                    std::num::NonZeroU32::new(width.get() as u32).unwrap(),
                                )
                            } else {
                                IssueExecutor::Cooperative(workers)
                            };
                            page.sections
                                .issue_on(buf, size, executor, &selection, Some(r))
                        },
                    )
                };
                if name == "drag" {
                    let old = surface.accepted_stamp();
                    issued += 1;
                    let (drawn, _) = issue(surface.plan(backing, epoch.clone()), pick.clone());
                    finished += 1;
                    let (retry, err) = surface.submit(drawn, |_, _, _| Err("busy"));
                    assert_eq!(err, Err(Rejection::Host("busy")));
                    assert_eq!(retry.known(), None);
                    let accepted = surface.accepted().unwrap();
                    assert_eq!(surface.accepted_stamp(), old);
                    assert_eq!(sampled_hits(size, |x, y| accepted.hit(x, y)), last_hits);
                    assert_ne!(displayed_hits, last_hits);
                    backing = retry;
                }
                issued += 1;
                let plan = surface.plan(backing, epoch);
                let (drawn, stats) =
                    if matches!(control, OutputControl::Transfer | OutputControl::Indexed) {
                        let previous = (slot + targets.len() - 1) % targets.len();
                        let selection = pick.clone();
                        let allow = !(1650..1800).contains(&ms);
                        let (drawn, source, _, stats, returned) =
                            retinue_frame::control::joined_output_with(
                                &pool,
                                width,
                                plan,
                                targets[previous].take(),
                                None,
                                products.take(),
                                move |page, r, bytes, workers, products| {
                                    if allow && let Some(index) = products {
                                        return page.sections.issue_indexed(
                                            bytes,
                                            size,
                                            retinue_frame::sections::IssueExecutor::Cooperative(
                                                workers,
                                            ),
                                            index,
                                            Some(r),
                                        );
                                    }
                                    page.sections.issue_target(
                                        bytes,
                                        size,
                                        workers,
                                        &selection,
                                        Some(r),
                                    )
                                },
                            );
                        products = returned;
                        targets[previous] = source;
                        (drawn, stats)
                    } else {
                        issue(plan, pick.clone())
                    };
                finished += 1;
                saved += stats.ready;
                isolated += stats.isolated;
                if ms < 1500 && stats.ready != 0 {
                    prior = pick;
                }
                if (1650..1800).contains(&ms) {
                    assert_eq!(stats.ready, 0, "evicted at {ms}ms");
                }
                let (t, result) = surface.submit(drawn, |pixels, page, _| {
                    if !dense
                        && run == 0
                        && let Some(dir) = &capture
                    {
                        let metadata = serde_json::json!({
                            "step": name, "size": size, "scale": scale, "time_ms": ms,
                            "visible": model.visible, "hits": displayed_hits
                        });
                        std::fs::write(dir.join(format!("{name}.bgra")), &*pixels).unwrap();
                        std::fs::write(
                            dir.join(format!("{name}.json")),
                            serde_json::to_vec(&metadata).unwrap(),
                        )
                        .unwrap();
                    }
                    let mut fresh = vec![0; pixels.len()];
                    page.sections
                        .issue_on(
                            &mut fresh,
                            size,
                            retinue_frame::sections::IssueExecutor::NativeControl(
                                std::num::NonZeroU32::new(width.get() as u32).unwrap(),
                            ),
                            &Selection::default(),
                            None,
                        )
                        .unwrap();
                    assert_eq!(
                        fresh.iter().any(|b| *b != 0),
                        model.visible,
                        "{name}: visible ink"
                    );
                    retinue_frame::control::check_native_repair(pixels, &fresh, name);
                    Ok::<_, ()>(())
                });
                result.unwrap();
                accepted += 1;
                targets[slot] = Some(t);
                if control == OutputControl::Indexed && name == "drag" {
                    // The motion trace changes pixels on every tick. Exercise
                    // an independent platform effect on the actual displayed
                    // page: release and reclaim the pointer without repaint.
                    let mut platform_hits = displayed_hits.clone();
                    for interactive in [false, true] {
                        let same = surface.accepted().unwrap().clone();
                        let effects = surface
                            .frame(same, size, |a, b| a.sections.changes(&b.sections))
                            .into_effects()
                            .ok()
                            .expect("unchanged displayed ink");
                        surface
                            .submit_effects(effects, |page| {
                                platform_hits = if interactive {
                                    sampled_hits(size, |x, y| page.hit(x, y))
                                } else {
                                    Vec::new()
                                };
                                Ok::<_, ()>(())
                            })
                            .unwrap();
                        assert_eq!(platform_hits.is_empty(), !interactive);
                    }
                    assert_eq!(platform_hits, displayed_hits);
                }
                last_hits = displayed_hits;
            }
            assert_eq!(
                (
                    issued + effects_only,
                    finished + effects_only,
                    accepted + effects_only
                ),
                (trace.len() + 1, trace.len() + 1, trace.len())
            );
            if reuse || control == OutputControl::Indexed {
                assert!(
                    saved > 0 && isolated > 0,
                    "expected both a ready hit and mandatory isolations"
                );
                eprintln!(
                    "Evaluate {percent}% {width} lanes: {issued} issued, {accepted} accepted, {isolated} mandatory rasters built, {saved} reused"
                );
            }
            // Starting a new check opens at the original, undragged location.
            input = Interaction::default();
        }
    }
}
