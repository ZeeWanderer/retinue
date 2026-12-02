//! Offline layer captures for tools/ui-reference/evaluate-motion.py.
use super::*;
use retinue_render::{PaintFrame, PaintInstance, RasterMode, Renderer, ResidencyPolicy};
use std::{
    fs,
    path::PathBuf,
    time::{Duration, Instant},
};

#[test]
#[ignore = "release benchmark: settled and interrupted replacements at 60 Hz"]
fn evaluate_replacement_benchmark() {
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
                    let mut view = EvaluatePanel::new().unwrap();
                    view.render_budget = crate::render_bench::render_threads();
                    view.composition
                        .set_render_host(retinue_render::RenderHost::new(
                            retinue_render::HostPolicy {
                                threads: view.render_budget.get(),
                                ..retinue_render::HostPolicy::overlay()
                            },
                        ));
                    (
                        view,
                        model,
                        results,
                        vec![0; size.0 as usize * size.1 as usize * 4],
                        Instant::now(),
                    )
                },
                |(view, model, other, pixels, origin), i| {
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
                    assert!(
                        view.poll_prepare_at(frame, model, &Interaction::default(), Some(now))
                            .unwrap()
                            .is_ready()
                    );
                    view.paint_prepared(
                        pixels,
                        Rect {
                            width: size.0,
                            height,
                            ..Default::default()
                        },
                    )
                    .unwrap();
                },
                |_| serde_json::json!({"frames_per_branch": period, "simulated_hz": 60}),
            ));
        }
    }
    crate::render_bench::report("poe2-replacement", cases);
}

pub(super) fn render(layers: &[PaintInstance], size: (u32, u32), area: Rect) -> Vec<u8> {
    let mut frame = PaintFrame::default();
    frame.replace(size, 1., layers.to_vec(), vec![]).unwrap();
    let mut renderer = Renderer::new(ResidencyPolicy::overlay(0));
    renderer.prepare(&frame, RasterMode::Replay);
    let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
    let mut painter = Painter::new(&mut pixels, size.0, size.1).unwrap();
    renderer.draw_with(&frame, &mut painter, area, |_, _| unreachable!());
    painter.finish().unwrap();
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
    let mut view = EvaluatePanel::new().unwrap();
    let start = Instant::now();
    let height = std::env::var("RETINUE_MOTION_HEIGHT").map_or(1160, |h| h.parse().unwrap());
    let size = (840, height);
    let frame = Frame {
        size,
        scale: 1.,
        zoom: 1.,
        phase: 0.,
    };
    let prep = |view: &mut EvaluatePanel, model: &EvaluateModel, now| {
        assert!(
            view.poll_prepare_at(frame, model, &Interaction::default(), Some(now))
                .unwrap()
                .is_ready()
        );
    };
    prep(&mut view, &model, start);
    let search_key = Key::new("evaluate.search-button", 0);
    let search = view
        .composition
        .frame()
        .instances()
        .iter()
        .find(|i| i.key == search_key)
        .unwrap();
    let search_y = search.origin().1;
    model.results = results.clone();
    let mut expanded = EvaluatePanel::new().unwrap();
    prep(&mut expanded, &model, start);
    let results_y = expanded
        .composition
        .frame()
        .instances()
        .iter()
        .find(|i| i.key == Key::new("evaluate.results", 0))
        .unwrap()
        .origin()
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
        let mut view = EvaluatePanel::new().unwrap();
        let mut last_raster = None;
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
            view.paint_prepared(&mut pixels, full).unwrap();
            save(format!("{us}-{case}.png"), &pixels);
            let layers = view.composition.frame().instances();
            let alpha = |name| {
                layers
                    .iter()
                    .find(|i| i.key == Key::new(name, 0))
                    .map_or(0, |i| match &i.program.commands()[..] {
                        [retinue_render::Command::Composite { alpha, .. }] => *alpha,
                        _ => 255,
                    })
            };
            let index = |key| layers.iter().position(|i| i.key == Key::new(key, 0));
            let search = index("evaluate.search-button");
            let results = index("evaluate.results");
            let raster = results.and_then(|i| match layers[i].program.commands().as_slice() {
                [retinue_render::Command::Composite { group, .. }] => {
                    Some(std::sync::Arc::downgrade(group))
                }
                _ => None,
            });
            let new_raster = raster
                .as_ref()
                .is_some_and(|r| last_raster.as_ref().is_none_or(|prev| !r.ptr_eq(prev)));
            last_raster = raster;
            if case == "collapse" {
                if let (Some(a), Some(b)) = (search, results) {
                    assert_eq!(a.abs_diff(b), 1, "swap only adjacent replacement layers");
                    let mut swapped = layers.to_vec();
                    swapped.swap(a, b);
                    // Only overlapping ink can change order. Preserve all other live pixels.
                    let overlap = layers[a]
                        .visible_bounds()
                        .intersection(layers[b].visible_bounds())
                        .intersection(area);
                    let control = render(layers, size, full);
                    let alt = render(&swapped, size, full);
                    for y in overlap.y..overlap.y + overlap.height {
                        let i = ((y * size.0 + overlap.x) * 4) as usize;
                        let row = i..i + overlap.width as usize * 4;
                        assert!(
                            control[row.clone()] == pixels[row.clone()],
                            "control differs at {us} us, row {y}"
                        );
                        pixels[row.clone()].copy_from_slice(&alt[row]);
                    }
                    save(format!("{us}-swapped.png"), &pixels);
                } else {
                    save(format!("{us}-swapped.png"), &pixels);
                }
            }
            metrics.push(serde_json::json!({"case":case,"us":us,"panel_height":view.panel.height,
                "results_raster_changed":new_raster, "results_size":results.map(|i|layers[i].program.size()),
                "search_y":search.map(|i|layers[i].origin().1),"results_y":results.map(|i|layers[i].origin().1),
                "search_over_results":search.zip(results).map(|(a,b)|a>b),
                "profiles_y":index("evaluate.profiles").map(|i|layers[i].origin().1),
                "search_alpha":alpha("evaluate.search-button"),"results_alpha":alpha("evaluate.results")}));
        }
    }
    fs::write(
        dir.join("metrics.json"),
        serde_json::to_vec_pretty(&metrics).unwrap(),
    )
    .unwrap();
}
