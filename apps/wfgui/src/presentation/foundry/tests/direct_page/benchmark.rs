use super::*;
use serde_json::json;

#[test]
#[ignore = "paired whole Foundry backing repair"]
fn frame_lab_foundry_source_benchmark() {
    let dst = std::env::var_os("FRAME_LAB_REPORT").unwrap();
    let lanes = NonZeroUsize::new(4).unwrap();
    let mut blocks = vec![];
    for scale in [1., 1.2] {
        for round in 0..18 {
            for index in 0..2 {
                let path = ["source-full", "source-repair"][(round + index) % 2];
                let mut view = Foundry::new(Default::default()).unwrap();
                let mut program = Program::default();
                let mut surface = RepairSurface::<Arc<Page>>::new(8);
                let pool = Executor::new(Limits {
                    participants: lanes,
                    tasks: 8,
                });
                let mut target = None;
                let mut last_size = (0, 0);
                let mut samples = vec![];
                for step in STEPS {
                    let start = Instant::now();
                    apply_with(&mut view, step, scale, |v, p| {
                        let page = surface.accepted().unwrap();
                        v.pointer_moved(p, page.hit(v, v.pointer), page.hit(v, p))
                    });
                    let size = view.size;
                    let len = size.0 as usize * size.1 as usize * 4;
                    let (prepared, area);
                    {
                        let epoch =
                            surface.frame(Arc::new(program.resolve(&view).0), size, |old, new| {
                                if path == "source-full" {
                                    Damage::Full
                                } else {
                                    old.changes(new)
                                }
                            });
                        if size != last_size {
                            target = Some(surface.target(vec![0; len]));
                        }
                        let plan = surface.plan(target.take().unwrap(), epoch);
                        area = plan.repair().area();
                        let partial = area < u64::from(size.0) * u64::from(size.1);
                        prepared = start.elapsed();
                        let (drawn, ()) =
                            joined(&pool, lanes, plan, move |page, region, buf, workers| {
                                let mut p = Painter::hosted(buf, size.0, size.1, workers)?;
                                page.issue(&mut p, partial.then_some(region));
                                p.finish()
                            });
                        let (back, ok) = surface.submit(drawn, |_, _, _| Ok::<_, ()>(()));
                        ok.unwrap();
                        target = Some(back);
                    }
                    samples.push((
                        step,
                        prepared.as_nanos() as u64,
                        start.elapsed().as_nanos() as u64,
                        area,
                    ));
                    last_size = size;
                }
                blocks.push(json!({"path":path,"round":round,"scale_pct":(scale*100.).round() as u32,"samples":samples}));
            }
        }
    }
    std::fs::write(dst,serde_json::to_vec(&json!({"workload":"foundry-source-issue-v1","participants":4,"buffers":1,
        "columns":["event","input_to_planned_ns","input_to_complete_ns","repair_pixels"],"blocks":blocks})).unwrap()).unwrap();
}

#[test]
#[ignore = "whole authored Foundry comparison; make bench-frame-lab-foundry"]
fn frame_lab_foundry_authored_benchmark() {
    let file = std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT");
    let lanes = NonZeroUsize::new(4).unwrap();
    let mut blocks = Vec::new();
    for scale in [1., 1.2] {
        for round in 0..20 {
            {
                let mut view = Foundry::new(Default::default()).unwrap();
                let mut program = Program::default();
                let pool = Executor::new(Limits {
                    participants: lanes,
                    tasks: 8,
                });
                let mut surface: Surface<Arc<Page>> = Surface::default();
                let mut target = None;
                let mut size_before = (0, 0);
                let mut samples = vec![];
                for step in STEPS {
                    let start = Instant::now();
                    apply_with(&mut view, step, scale, |v, p| {
                        let page = surface.accepted().unwrap().scene();
                        v.pointer_moved(p, page.hit(v, v.pointer), page.hit(v, p))
                    });
                    let size = view.size;
                    let len = size.0 as usize * size.1 as usize * 4;
                    let prepared;
                    let builds;
                    {
                        let (page, n) = program.resolve(&view);
                        builds = n;
                        let epoch = surface.frame(Arc::new(page));
                        if size != size_before {
                            target = Some(surface.target(vec![0; len]));
                        }
                        prepared = start.elapsed();
                        let drawn = draw(&pool, lanes, target.take().unwrap(), epoch, size);
                        let (back, ok) = surface.submit(drawn, |_, _| Ok::<_, ()>(()));
                        ok.unwrap();
                        target = Some(back);
                    }
                    samples.push((
                        step,
                        prepared.as_nanos() as u64,
                        start.elapsed().as_nanos() as u64,
                        builds,
                    ));
                    size_before = size;
                }
                blocks.push(json!({"path":"direct","round":round,"scale_pct":(scale*100.).round() as u32,"samples":samples}));
            }
        }
    }
    std::fs::write(file,serde_json::to_vec(&json!({"workload":"foundry-authored-full-repair-v1","participants":4,
        "presentation":"headless full repair; idle event is an exposure; not scanout",
        "columns":["event","input_to_prepared_ns","input_to_complete_ns","card_builds"],"blocks":blocks})).unwrap()).unwrap();
}
