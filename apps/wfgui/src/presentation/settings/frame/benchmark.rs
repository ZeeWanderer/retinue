use super::*;
mod target;
use retinue_frame::surface::Surface;
use retinue_render::work::{Executor, Graph, Limits, Priority};
use std::{
    num::{NonZeroU32, NonZeroUsize},
    time::Instant,
};

#[derive(Clone, Copy)]
struct Event {
    size: Size,
    pointer: Option<(u32, u32)>,
}

fn run(case: &str, scale: f32, mut sample: impl FnMut(u128, u128)) {
    const SIZE: Size = (980, 620);
    // Use the same 4-participant limit, maximum-sized backing and input
    // sequence. Force a clear + full repair; idle surfaces do not repaint.
    let capacity = (SIZE.0 * SIZE.1 * 4) as usize;
    let fixture = Snapshot::fixture();
    let events = (0..96).map(|i| Event {
        size: if case == "reflow" && i % 2 == 1 {
            (680, SIZE.1)
        } else {
            SIZE
        },
        pointer: (case == "hover").then_some(if i % 2 == 1 {
            (878, (153. * scale).round() as u32)
        } else {
            (4, 8)
        }),
    });
    let lanes = NonZeroUsize::new(4).unwrap();
    {
        let mut state = SettingsProgram::new(
            FontScope::default(),
            SIZE,
            scale,
            Data {
                storage: fixture,
                ..Default::default()
            },
            0,
            None,
            Interaction::default(),
            None,
        );
        let pool = Executor::new(Limits {
            participants: lanes,
            tasks: 8,
        });
        let mut surface = Surface::<Epoch>::default();
        let mut target = surface.target(vec![0; capacity]);
        for (i, e) in events.enumerate() {
            let start = Instant::now();
            state.set_size(e.size);
            if let Some((x, y)) = e.pointer {
                state.set_interaction(Interaction {
                    hover: surface.accepted().and_then(|f| f.scene().hit(x, y)),
                    ..Default::default()
                });
            }
            let frame = surface.frame(state.resolve().0.clone());
            let prepared = Instant::now();
            let mut graph = Graph::default();
            let mut result = graph.add_parallel_owned(&[], lanes, move |_, workers| {
                Ok(target
                    .draw(frame, |epoch, _, bytes| {
                        let len = (e.size.0 * e.size.1 * 4) as usize;
                        let mut p =
                            Painter::hosted(&mut bytes[..len], e.size.0, e.size.1, workers)?;
                        p.clear();
                        epoch.paint(&mut p)?;
                        p.finish()
                    })
                    .ok()
                    .expect("render target"))
            });
            pool.submit(graph, Priority::Foreground, || {})
                .unwrap()
                .wait()
                .unwrap();
            let (back, accepted) =
                surface.submit(result.take().unwrap().unwrap(), |_, _| Ok::<_, ()>(()));
            accepted.unwrap();
            target = back;
            let end = Instant::now();
            if case == "hover" {
                assert_eq!(
                    surface.accepted().unwrap().scene().interaction.hover,
                    (i % 2 == 1).then_some(Action::Refresh)
                );
            }
            if i >= 16 {
                sample((prepared - start).as_nanos(), (end - start).as_nanos());
            }
        }
    }
}

#[test]
#[ignore = "authored Settings frame benchmark"]
fn frame_lab_settings_authored_benchmark() {
    let file = std::env::var_os("FRAME_LAB_REPORT").expect("set FRAME_LAB_REPORT");
    let mut blocks = Vec::new();
    for scale in [1., 1.2] {
        for case in ["exposure", "hover", "reflow"] {
            for round in 0..4 {
                {
                    let mut samples = vec![];
                    run(case, scale, |prepare, total| {
                        samples.push([prepare as u64, total as u64])
                    });
                    blocks.push(serde_json::json!({"scale":scale,"case":case,"path":"authored","round":round,"ns":samples}));
                }
            }
        }
    }
    let report = serde_json::json!({"workload":"settings-authored-full-repair-v1","participants":4,
        "size_px":[980,620],"alternate_width_px":680,"warmup_per_block":16,
        "columns":["input_through_prepare_ns","input_through_join_ns"],"blocks":blocks});
    std::fs::write(file, serde_json::to_vec(&report).unwrap()).unwrap();
}
