use super::super::frame_candidate::{Page, Program};
use super::{
    frame_oracle::{STEPS, apply_with, probes},
    *,
};
use retinue_frame::surface::{Drawn, Frame, Rejection, Surface, Target};
use retinue_render::work::{Executor, Graph, Limits, Priority};
use std::{num::NonZeroUsize, sync::Arc};
mod asset;
mod benchmark;
mod transfer;
use retinue_frame::control::joined;
use retinue_frame::surface::repair::RepairSurface;

fn draw(
    pool: &Executor,
    lanes: NonZeroUsize,
    target: Target<Vec<u8>>,
    epoch: Frame<Arc<Page>>,
    size: (u32, u32),
) -> Drawn<Arc<Page>, Vec<u8>> {
    let mut graph = Graph::default();
    let mut result = graph.add_parallel_owned(&[], lanes, move |_, workers| {
        Ok(target
            .draw(epoch, |page, _, buf| {
                let mut p = Painter::hosted(buf, size.0, size.1, workers)?;
                page.paint(&mut p);
                p.finish()
            })
            .map_err(|(_, error)| error)
            .expect("native Foundry frame"))
    });
    pool.submit(graph, Priority::Foreground, || {})
        .unwrap()
        .wait()
        .unwrap();
    result.take().unwrap().unwrap()
}

#[test]
fn frame_lab_foundry_direct_page() {
    let lanes = NonZeroUsize::new(4).unwrap();
    let pool = Executor::new(Limits {
        participants: lanes,
        tasks: 8,
    });
    for (percent, scale) in [(100, 1.), (120, 1.2)] {
        let capture = std::env::var_os("RETINUE_FRAME_CAPTURE_DIR")
            .map(|dir| std::path::PathBuf::from(dir).join(format!("foundry-{percent}")));
        if let Some(dir) = &capture {
            std::fs::create_dir_all(dir).unwrap();
        }
        let mut authored = Foundry::new(Default::default()).unwrap();
        let mut model = Foundry::new(Default::default()).unwrap();
        let mut program = Program::default();
        let mut surface = RepairSurface::<Arc<Page>>::new(8);
        let initial_builds = model.composition.borrow().grid_builds();
        let mut buffers = [None, None];
        let mut size_before = (0, 0);
        let mut prior_hits = Vec::new();
        for (n, step) in STEPS.into_iter().enumerate() {
            apply_with(&mut authored, step, scale, Foundry::pointer_move);
            apply_with(&mut model, step, scale, |v, p| {
                let accepted = surface.accepted().unwrap();
                v.pointer_moved(p, accepted.hit(v, v.pointer), accepted.hit(v, p))
            });
            let (page, builds) = {
                // Any candidate attempt to query the stock tree/renderer panics.
                let _no_stock = model.composition.borrow_mut();
                program.resolve(&model)
            };
            if step == "idle" {
                assert_eq!(builds, 0);
            }
            if step == "reorder" {
                assert!(builds <= 2, "unchanged IDs rebuilt: {builds}");
            }
            let mut expected = vec![0; model.size.0 as usize * model.size.1 as usize * 4];
            let mut p = Painter::new(&mut expected, model.size.0, model.size.1).unwrap();
            page.paint(&mut p);
            p.finish().unwrap();
            let expected_hits = probes(&authored, |p| authored.hit(p));
            let size = model.size;
            if size != size_before {
                buffers = [None, None];
                size_before = size;
            }
            let epoch = surface.frame(Arc::new(page), size, |a, b| a.changes(b));
            let issue = |p| {
                joined(&pool, lanes, p, move |page: &Arc<Page>, r, buf, workers| {
                    let mut paint = Painter::hosted(buf, size.0, size.1, workers)?;
                    page.issue(&mut paint, Some(r));
                    paint.finish()
                })
                .0
            };
            let mut target = buffers[n % 2]
                .take()
                .unwrap_or_else(|| surface.target(vec![0x69; expected.len()]));
            if step == "reorder" {
                let displayed = surface.accepted_stamp();
                let rejected = issue(surface.plan(target, epoch.clone()));
                let (retry, reason) = surface.submit(rejected, |_, _, _| Err("busy"));
                assert_eq!(reason, Err(Rejection::Host("busy")));
                assert_eq!(retry.known(), None);
                let accepted = surface.accepted().unwrap();
                assert_eq!(surface.accepted_stamp(), displayed);
                assert_eq!(probes(&model, |p| accepted.hit(&model, p)), prior_hits);
                assert_ne!(expected_hits, prior_hits, "replacement must change input");
                target = retry;
            }
            let drawn = issue(surface.plan(target, epoch));
            let (target, result) = surface.submit(drawn, |pixels, _, damage| {
                if step == "idle" {
                    assert_eq!(*damage, retinue_render::damage::Damage::None);
                }
                if let Some(dir) = &capture {
                    std::fs::write(dir.join(format!("{step}.bgra")), pixels.as_slice()).unwrap();
                }
                retinue_frame::control::check_native_repair(pixels, &expected, step);
                Ok::<_, ()>(())
            });
            result.unwrap();
            buffers[n % 2] = Some(target);
            let page = surface.accepted().unwrap();
            let actual = probes(&model, |p| page.hit(&model, p));
            if let Some(dir) = &capture {
                let data = serde_json::json!({"step":step,"size":size,"scale":scale,"hits":actual});
                std::fs::write(
                    dir.join(format!("{step}.json")),
                    serde_json::to_vec(&data).unwrap(),
                )
                .unwrap();
            }
            assert_eq!(
                retinue_frame::control::reachable_actions(&actual),
                retinue_frame::control::reachable_actions(&expected_hits),
                "{percent}/{step}: reachable controls"
            );
            assert_eq!(
                model.composition.borrow().grid_builds(),
                initial_builds,
                "stock layout executed during {step}"
            );
            prior_hits = actual;
        }
        let (x, y, id) = prior_hits
            .iter()
            .find(|(_, _, s)| s.starts_with("component:"))
            .unwrap();
        let removed = id.split(':').nth(1).unwrap();
        model.snapshot.items.retain(|c| c.id != removed);
        assert_eq!(
            surface
                .accepted()
                .unwrap()
                .hit(&model, (f64::from(*x) + 0.5, f64::from(*y) + 0.5)),
            None,
            "retired card must not redirect a click to its successor"
        );
    }
}
