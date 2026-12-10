//! Offline layer captures for tools/ui-reference/evaluate-motion.py.
mod exposure;
use super::super::fixture::PanelFixture;
use super::*;
use retinue_frame::sections::{IssueExecutor, Sections};
use std::{
    fs,
    path::PathBuf,
    time::{Duration, Instant},
};

#[test]
#[ignore = "release benchmark: settled and interrupted replacements at 60 Hz"]
fn evaluate_replacement_benchmark() {
    use retinue_frame::sections::{SurfaceProducts, Target};
    use retinue_render::work::Graph;
    let mut cases = Vec::new();
    for height in [640, 1160] {
        for period in [8, 40] {
            let size = (840, height);
            let name = if period == 8 { "interrupt" } else { "replace" };
            if !crate::render_bench::selected(name) {
                continue;
            }
            cases.push(crate::render_bench::measure(
                name,
                size,
                1.,
                || {
                    let mut model = super::tests::fixture();
                    let results = model.results.take();
                    let width = crate::render_bench::render_threads();
                    let host = retinue_render::RenderHost::new(retinue_render::HostPolicy {
                        threads: width.get(),
                        ..retinue_render::HostPolicy::overlay()
                    });
                    let lanes =
                        std::num::NonZeroUsize::new(host.task_threads(width).get() as usize)
                            .unwrap();
                    (
                        PanelArtwork::new().unwrap(),
                        direct::Live::default(),
                        model,
                        results,
                        vec![0; size.0 as usize * size.1 as usize * 4],
                        Instant::now(),
                        host.executor(),
                        lanes,
                        SurfaceProducts::default(),
                    )
                },
                |(art, live, model, other, pixels, origin, executor, lanes, products), i| {
                    if i != 0 && i % period == 0 {
                        std::mem::swap(&mut model.results, other);
                    }
                    let frame = Frame {
                        size,
                        scale: 1.,
                        zoom: 1.,
                        phase: 0.,
                    };
                    let now = *origin + Duration::from_micros(i as u64 * 1_000_000 / 60);
                    live.prepare(art, frame, model, &Interaction::default(), now)
                        .unwrap();
                    let mut graph = Graph::default();
                    // The stock workload requests full exposure on every tick, including settled frames.
                    let target = live.scene().unwrap().enqueue_surface(
                        &mut graph,
                        std::mem::take(pixels),
                        size,
                        None,
                        products,
                        *lanes,
                    );
                    let Target::Pending(mut output) = target else {
                        panic!("missing full repaint")
                    };
                    executor.submit_frame(graph, || {}).unwrap().wait().unwrap();
                    *pixels = output.take().unwrap().unwrap();
                    live.presented(art);
                },
                |_| serde_json::json!({"frames_per_branch": period, "simulated_hz": 60}),
            ));
        }
    }
    crate::render_bench::report("poe2-replacement", cases);
}

pub(super) fn render(scene: &Sections, size: (u32, u32), area: Rect) -> Vec<u8> {
    let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
    scene
        .issue_on(
            &mut pixels,
            size,
            IssueExecutor::NativeControl(std::num::NonZeroU32::MIN),
            &Default::default(),
            Some(&area.into()),
        )
        .unwrap();
    pixels
}

#[test]
#[ignore = "offline visual comparison; invoked by evaluate-motion.py"]
fn capture_evaluate_motion() {
    let dir = PathBuf::from(std::env::var_os("RETINUE_MOTION_DIR").unwrap());
    let samples: Vec<u64> =
        serde_json::from_slice(&fs::read(dir.join("samples.json")).unwrap()).unwrap();
    assert!(samples.windows(2).all(|w| w[0] < w[1]));
    let mut model = super::tests::fixture();
    let results = model.results.take();
    let mut view = PanelFixture::new().unwrap();
    let start = Instant::now();
    let height = std::env::var("RETINUE_MOTION_HEIGHT").map_or(1160, |h| h.parse().unwrap());
    let size = (840, height);
    let frame = Frame {
        size,
        scale: 1.,
        zoom: 1.,
        phase: 0.,
    };
    let prep = |view: &mut PanelFixture, model: &EvaluateModel, now| {
        view.present_at(frame, model, &Interaction::default(), Some(now))
            .unwrap();
    };
    prep(&mut view, &model, start);
    let search_key = Key::new("evaluate.search-button", 0);
    let search_y = view
        .scene()
        .sources()
        .find(|(key, _)| *key == search_key)
        .unwrap()
        .1
        .origin
        .1;
    model.results = results.clone();
    let mut expanded = PanelFixture::new().unwrap();
    prep(&mut expanded, &model, start);
    let results_y = expanded
        .scene()
        .sources()
        .find(|(key, _)| *key == Key::new("evaluate.results", 0))
        .unwrap()
        .1
        .origin
        .1;
    let y = (search_y.min(results_y) - 28).max(0) as u32;
    let area = Rect {
        x: view.panel.x,
        y,
        width: view.panel.width,
        height: (216 + search_y.abs_diff(results_y)).min(height.saturating_sub(y)),
    };
    assert!(area.y + area.height <= size.1);
    let save = |name: String, pixels: &[u8]| {
        let cropped: Vec<u8> = (area.y..area.y + area.height)
            .flat_map(|y| {
                let start = ((y * size.0 + area.x) * 4) as usize;
                pixels[start..start + area.width as usize * 4]
                    .iter()
                    .copied()
            })
            .collect();
        retinue_render::painter::straight_rgba(&cropped, area.width, area.height)
            .unwrap()
            .save(dir.join(name))
            .unwrap();
    };
    let full = Rect {
        width: size.0,
        height: size.1,
        ..Default::default()
    };
    let mut metrics = Vec::new();
    for case in ["replace", "interrupt", "collapse"] {
        let mut view = PanelFixture::new().unwrap();
        let mut previous: Option<std::sync::Arc<Sections>> = None;
        model.results = (case == "collapse").then(|| results.clone().unwrap());
        prep(&mut view, &model, start);
        let origin = start + Duration::from_secs(1);
        for &us in &samples {
            model.results = if case == "collapse" || case == "interrupt" && us >= 128_000 {
                None
            } else {
                results.clone()
            };
            prep(&mut view, &model, origin + Duration::from_micros(us));
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint_presented(&mut pixels, full).unwrap();
            save(format!("{us}-{case}.png"), &pixels);
            let scene = view.scene();
            let layers = scene.sources().collect::<Vec<_>>();
            let index = |name| layers.iter().position(|(key, _)| *key == Key::new(name, 0));
            let alpha = |name| index(name).map_or(0, |i| layers[i].1.opacity);
            let search = index("evaluate.search-button");
            let results = index("evaluate.results");
            let changed = results.is_some_and(|i| {
                previous
                    .as_ref()
                    .and_then(|old| old.sources().find(|(k, _)| *k == layers[i].0))
                    .is_none_or(|(_, old)| !std::ptr::eq(old.product, layers[i].1.product))
            });
            previous = Some(scene.clone());
            if case == "collapse" {
                if let (Some(a), Some(b)) = (search, results) {
                    assert_eq!(a.abs_diff(b), 1, "swap only adjacent replacement layers");
                    let mut swapped: Vec<_> = (0..layers.len()).collect();
                    swapped.swap(a, b);
                    // Only overlapping ink can change order. Preserve all other live pixels.
                    let overlap = layers[a]
                        .1
                        .coverage
                        .intersection(layers[b].1.coverage)
                        .intersection(area);
                    let alt = render(&scene.select_local(swapped), size, full);
                    for y in overlap.y..overlap.y + overlap.height {
                        let i = ((y * size.0 + overlap.x) * 4) as usize;
                        let row = i..i + overlap.width as usize * 4;
                        pixels[row.clone()].copy_from_slice(&alt[row]);
                    }
                    save(format!("{us}-swapped.png"), &pixels);
                } else {
                    save(format!("{us}-swapped.png"), &pixels);
                }
            }
            metrics.push(serde_json::json!({"case":case,"us":us,"panel_height":view.panel.height,
                "results_ink_changed":changed, "results_size":results.map(|i| { let b = layers[i].1.product.bounds(); [b.width, b.height] }),
                "search_y":search.map(|i|layers[i].1.origin.1),"results_y":results.map(|i|layers[i].1.origin.1),
                "search_over_results":search.zip(results).map(|(a,b)|a>b),
                "profiles_y":index("evaluate.profiles").map(|i|layers[i].1.origin.1),
                "search_alpha":alpha("evaluate.search-button"),"results_alpha":alpha("evaluate.results")}));
        }
    }
    fs::write(
        dir.join("metrics.json"),
        serde_json::to_vec_pretty(&metrics).unwrap(),
    )
    .unwrap();
}
