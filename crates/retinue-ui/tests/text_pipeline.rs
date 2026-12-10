use parley::{Alignment, AlignmentOptions, FontContext, LayoutContext, StyleProperty};
use retinue_frame::sections::SurfaceProducts;
use retinue_frame::surface::offscreen::Offscreen;
use retinue_render::{
    Color, HostPolicy, PaintFrame, PaintInstance, ProgramStore, Rect, RenderHost, painter::Painter,
    text::Blob,
};
use retinue_ui::drawing::text::shaping::ShapedText;
use retinue_ui::lowering::programs::Programs;
use serde_json::json;
use std::num::NonZeroUsize;
use std::{hint::black_box, sync::Arc, time::Instant};

#[allow(dead_code)]
#[path = "../../../tools/benchmarks/support.rs"]
mod bench;

const FONT: &[u8] = include_bytes!("../../../assets/fonts/roboto/Roboto-Regular.ttf");
const SIZE: (u32, u32) = (1720, 460);
const FONT_SIZE: f32 = 16.0;

fn fonts() -> FontContext {
    let mut fonts = FontContext::new();
    fonts
        .collection
        .register_fonts(Blob::new(Arc::new(FONT)), None);
    fonts
}

fn layout(text: &str, fonts: &mut FontContext, context: &mut LayoutContext<()>) -> ShapedText {
    let mut builder = context.ranged_builder(fonts, text, 1.0, false);
    builder.push_default(StyleProperty::FontFamily("Roboto".into()));
    builder.push_default(StyleProperty::FontSize(FONT_SIZE));
    let mut layout = builder.build(text);
    layout.break_all_lines(None);
    layout.align(Alignment::Start, AlignmentOptions::default());
    ShapedText::from_layout(text, layout).unwrap()
}

#[test]
#[ignore = "text migration experiment; use make bench BENCH_SUITE=text-pipeline"]
fn text_pipeline_benchmark() {
    let mut fonts = fonts();
    let mut context = LayoutContext::<()>::new();
    let labels: Vec<_> = (0..48)
        .map(|i| format!("Galvanized Aptitude {i}"))
        .collect();
    let started = Instant::now();
    let texts: Vec<_> = labels
        .iter()
        .map(|s| layout(s, &mut fonts, &mut context))
        .collect();
    let resolve_ns = started.elapsed().as_nanos() as u64;
    let changed: Vec<_> = (0..4)
        .map(|i| {
            layout(
                &format!("Galvanized Aptitude {i}!"),
                &mut fonts,
                &mut context,
            )
        })
        .collect();
    let threads = bench::render_threads();
    let mut cases = Vec::new();
    if bench::selected("shape-and-resolve") {
        cases.push(bench::measure(
            "shape-and-resolve",
            (0, 0),
            1.0,
            || (fonts, context),
            |(fonts, context), i| {
                black_box(layout(&labels[i % labels.len()], fonts, context));
            },
            |_| json!({"labels_initial_resolve_ns": resolve_ns, "labels": labels.len()}),
        ));
    }
    for scale in [1.0f32, 1.2] {
        if bench::selected("native-repaint") {
            let mut submission = Vec::new();
            let mut completion = Vec::new();
            let native = bench::measure(
                "native-repaint",
                SIZE,
                scale,
                || {
                    (
                        vec![0; (SIZE.0 * SIZE.1 * 4) as usize],
                        texts
                            .iter()
                            .map(|t| t.prepare().unwrap())
                            .collect::<Vec<_>>(),
                    )
                },
                |(pixels, prepared), frame| {
                    let started = Instant::now();
                    let mut painter =
                        Painter::with_threads(pixels, SIZE.0, SIZE.1, threads).unwrap();
                    painter.clear();
                    for (i, text) in prepared.iter().enumerate() {
                        let origin = (
                            ((i % 8) as f64 * 174.0 + 4.0) * scale as f64,
                            ((i / 8) as f64 * 48.0 + 12.0) * scale as f64,
                        );
                        text.draw(&mut painter, origin, scale as f64, Color::rgb(0xeeeeee));
                    }
                    let submitted = started.elapsed().as_nanos() as u64;
                    let finish = Instant::now();
                    painter.finish().unwrap();
                    if frame >= 6 {
                        submission.push(submitted);
                        completion.push(finish.elapsed().as_nanos() as u64);
                    }
                },
                |_| {
                    json!({"labels": labels.len(), "glyphs": texts.iter().flat_map(|t| t.runs())
                .map(|r| r.glyphs().len()).sum::<usize>()})
                },
            );
            let mut native = native;
            native["submission_ns"] = json!(submission);
            native["completion_ns"] = json!(completion);
            cases.push(native);
        }
        for (name, reuse, changing, host_policy) in [
            ("retained-replay", false, false, None),
            ("retained-reuse", true, false, None),
            ("retained-changing-replay", false, true, None),
            ("retained-changing-reuse", true, true, None),
            ("desktop-reuse", true, false, Some(HostPolicy::desktop())),
            ("overlay-reuse", true, false, Some(HostPolicy::overlay())),
            (
                "desktop-changing-reuse",
                true,
                true,
                Some(HostPolicy::desktop()),
            ),
            (
                "overlay-changing-reuse",
                true,
                true,
                Some(HostPolicy::overlay()),
            ),
        ] {
            if !bench::selected(name) {
                continue;
            }
            let clip = Rect {
                width: SIZE.0,
                height: SIZE.1,
                ..Rect::default()
            };
            let warmup_frames = if host_policy.is_some() { 64 } else { 5 };
            let mut startup = Vec::new();
            let mut measured = bench::measure_with_warmup(
                name,
                SIZE,
                scale,
                warmup_frames,
                || {
                    let mut store = ProgramStore::default();
                    let mut states = Vec::new();
                    for variant in 0..=usize::from(changing) {
                        let items = texts
                            .iter()
                            .enumerate()
                            .map(|(i, text)| {
                                let text = if variant != 0 {
                                    changed.get(i).unwrap_or(text)
                                } else {
                                    text
                                };
                                let origin =
                                    ((i % 8) as f32 * 174.0 + 4.0, (i / 8) as f32 * 48.0 + 12.0);
                                let program = store
                                    .record(
                                        i as u64 + 1,
                                        (SIZE.0 as f32 / scale, SIZE.1 as f32 / scale),
                                        scale,
                                        Arc::new(
                                            text.commands(origin, Color::rgb(0xeeeeee)).collect(),
                                        ),
                                    )
                                    .unwrap();
                                PaintInstance::new((i as u64 + 1).into(), program, (0, 0), clip)
                            })
                            .collect::<Vec<_>>();
                        states.push(items);
                    }
                    let mut frame = PaintFrame::default();
                    frame
                        .replace(SIZE, scale, states[0].clone(), Vec::new())
                        .unwrap();
                    let host = RenderHost::new(host_policy.unwrap_or(HostPolicy {
                        threads: threads.get(),
                        ..HostPolicy::desktop()
                    }));
                    let lanes =
                        NonZeroUsize::new(host.task_threads(threads).get() as usize).unwrap();
                    let target = Offscreen {
                        size: SIZE,
                        background: [0; 4],
                        products: if reuse {
                            SurfaceProducts::default()
                        } else {
                            SurfaceProducts::new(0, NonZeroUsize::MIN)
                        },
                    };
                    (
                        vec![0; (SIZE.0 * SIZE.1 * 4) as usize],
                        frame,
                        (Programs::default(), target, host.executor(), lanes),
                        states,
                    )
                },
                |(pixels, frame, (programs, target, pool, lanes), states), index| {
                    let started = (index <= warmup_frames).then(Instant::now);
                    if changing {
                        frame
                            .replace(SIZE, scale, states[index % 2].clone(), Vec::new())
                            .unwrap();
                    }
                    let scene = programs.root(|db| db.leaf(frame)).unwrap();
                    *pixels = target
                        .draw(&scene, std::mem::take(pixels), None, pool, *lanes)
                        .unwrap();
                    if let Some(started) = started {
                        startup.push(started.elapsed().as_nanos() as u64);
                    }
                },
                |(_, _, (_, target, _, lanes), _)| {
                    json!({"labels":labels.len(), "participants":lanes.get(),
                        "surface_product_bytes": target.products.pixel_budget().0,
                        "reuse":reuse, "changing_labels": if changing { 4 } else { 0 }})
                },
            );
            measured["startup_frame_ns"] = json!(startup);
            cases.push(measured);
        }
    }
    bench::report_with_scope(
        "text",
        cases,
        "Text-only experiment, 48 labels, same strings and font. Shape case includes layout, ink bounds and run resolution. Native submission can auto-flush; completion is the final flush only. Retained cases resolve immutable sections, admit the surface graph and finish native drawing. Reuse cases allow optional products; replay uses no retention. Changing cases alternate four precompiled labels, excluding reshaping. Desktop and overlay cases use the host participant cap. No presentation or game.",
    );
}
