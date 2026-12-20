use std::num::NonZeroU32;
#[cfg(feature = "geometry-census")]
pub(crate) mod entry_cost;

#[cfg(feature = "layout-profiling")]
pub(crate) fn layout_work(sample: &retinue_ui::profiling::layout::Sample) -> serde_json::Value {
    let phases: serde_json::Map<_, _> = retinue_ui::profiling::layout::PHASES
        .into_iter()
        .zip(sample.ns)
        .map(|(name, ns)| (name.to_owned(), ns.into()))
        .collect();
    serde_json::json!({
        "jobs": sample.jobs, "granted": sample.granted, "batched_grants": sample.batched_grants,
        "computed": sample.computed, "slots": sample.slots, "groups": sample.groups,
        "phases_ns": phases,
    })
}

#[cfg(feature = "layout-profiling")]
pub(crate) struct ParagraphFrames {
    trace: retinue_ui::profiling::layout::paragraphs::ParagraphTrace,
    frames: Vec<Vec<[usize; 2]>>,
}

#[cfg(feature = "layout-profiling")]
impl ParagraphFrames {
    pub(crate) fn enabled() -> Option<Self> {
        (std::env::var_os("GUI_BENCH_TEXT_KEYS").is_some()).then(|| Self {
            trace: retinue_ui::profiling::layout::paragraphs::ParagraphTrace::start(),
            frames: Vec::new(),
        })
    }

    pub(crate) fn finish_frame(&mut self) {
        self.frames.push(self.trace.take_frame());
    }

    pub(crate) fn attach(self, report: &mut serde_json::Value) {
        report["paragraph_keys"] = serde_json::json!(self.frames);
    }
}

pub(crate) fn measure_demand(view: &super::Shell) {
    std::hint::black_box(super::resources::requests(view));
}

pub fn threads() -> NonZeroU32 {
    std::env::var("GUI_BENCH_THREADS")
        .ok()
        .map(|value| {
            let count: u32 = value.parse().expect("GUI_BENCH_THREADS must be an integer");
            assert!((1..=8).contains(&count));
            NonZeroU32::new(count).unwrap()
        })
        .unwrap_or_else(retinue_ui::desktop::render_threads)
}

pub fn scales(default: &[f64]) -> Vec<f64> {
    match std::env::var("GUI_BENCH_SCALES") {
        Ok(value) => parse_scales(&value).expect("invalid GUI_BENCH_SCALES"),
        Err(std::env::VarError::NotPresent) => default.to_vec(),
        Err(error) => panic!("invalid GUI_BENCH_SCALES: {error}"),
    }
}

fn parse_scales(value: &str) -> Result<Vec<f64>, String> {
    let mut scales = Vec::new();
    for token in value.split(',').map(str::trim) {
        let scale = token
            .parse::<f64>()
            .map_err(|_| format!("expected a scale ratio, got {token:?}"))?;
        if !(0.75..=2.0).contains(&scale) {
            return Err(format!("scale must be between 0.75 and 2.0: {token}"));
        }
        let scale = (scale * 100.0).round() / 100.0;
        if scales.contains(&scale) {
            return Err(format!("duplicate rendered scale: {token}"));
        }
        scales.push(scale);
    }
    Ok(scales)
}

#[test]
fn scale_list_preserves_order_and_report_precision() {
    assert_eq!(
        parse_scales("1.2, 0.9, 1, 1.5").unwrap(),
        [1.2, 0.9, 1.0, 1.5]
    );
    assert_eq!(parse_scales("1.234,1.236").unwrap(), [1.23, 1.24]);
    assert_eq!(parse_scales("0.75,2").unwrap(), [0.75, 2.0]);
}

#[test]
fn scale_list_rejects_invalid_or_duplicate_scales() {
    for value in [
        "",
        "1,",
        "90%",
        "0",
        "-1",
        "NaN",
        "inf",
        "1e100",
        "1e-100",
        "90",
        "0.74",
        "2.01",
        "1,1.0",
        "1,1.00000001",
        "1,1.004",
    ] {
        assert!(parse_scales(value).is_err(), "{value}");
    }
}

#[test]
#[ignore = "Foundry resource demand, hover and image delivery; set GUI_BENCH_OUTPUT"]
fn foundry_demand_benchmark() {
    use super::resources;
    use crate::{
        data::{
            foundry::{self, Asset, Descriptor},
            storage::Snapshot,
        },
        presentation::shell::{Page, Shell},
    };
    use retinue_render::{
        damage::Damage, image::RgbaImage, painter::RasterImage, resources::ResourceCache,
    };
    use serde_json::json;
    use std::{hint::black_box, time::Instant};

    let mut cases = Vec::new();
    for scale in scales(&[1.0, 1.2]) {
        for consumers in [0, 1, 8] {
            let mut shell = Shell::new(Some(Snapshot::fixture()), scale as f32).unwrap();
            shell.resize((2560, 1440), 1.0).unwrap();
            shell.set_page(Page::Foundry);
            let mut fixture = foundry::fixture();
            let mut descriptors = Vec::new();
            for (i, card) in fixture.items.iter_mut().enumerate() {
                let mut asset = |id: String| {
                    let image_name = format!("{id}.png");
                    descriptors.push(Descriptor {
                        path: image_name.clone().into(),
                        id: id.clone(),
                        digest: format!("{:064x}", descriptors.len() + 1),
                    });
                    Some(Asset {
                        id,
                        source: "wfcd".into(),
                        image_name,
                    })
                };
                card.asset = asset(if i < consumers {
                    "shared".into()
                } else {
                    card.id.clone()
                });
                for part in &mut card.components {
                    part.asset = asset(part.id.clone());
                }
            }
            shell.foundry.update(fixture);
            shell.foundry.assets(descriptors);
            let mut demand = resources::Demand::default();
            let prepare = |shell: &Shell| {
                shell.prepare_paint();
                if let Some(accept) = shell.presentation_receipt() {
                    accept();
                }
            };
            prepare(&shell);
            let first = demand.changed(&shell).unwrap();
            let grid = shell.foundry.viewport;
            let mut hover = Vec::new();
            for i in 0..61 {
                let start = Instant::now();
                let x = grid.x + 50 + if i % 2 == 0 { 0 } else { grid.width / 2 };
                black_box(shell.foundry.pointer_move((x as f64, (grid.y + 40) as f64)));
                prepare(&shell);
                let through_receipt = start.elapsed().as_nanos();
                let start = Instant::now();
                assert!(demand.changed(&shell).is_none());
                let reused = start.elapsed().as_nanos();
                let start = Instant::now();
                black_box(resources::requests(&shell));
                hover.push([through_receipt, reused, start.elapsed().as_nanos()]);
            }
            let mut deliveries = Vec::new();
            let mut cache = ResourceCache::new(4096);
            for round in 0..32 {
                let d = Descriptor {
                    id: "shared".into(),
                    path: "shared.png".into(),
                    digest: format!("{:064x}", 10000 + round),
                };
                let key = d.key((105.0 * scale).round() as u32).unwrap();
                shell.foundry.assets(vec![d]);
                let next = demand.changed(&shell).unwrap();
                assert_eq!(next.images.iter().any(|r| r.key == key), consumers > 0);
                let image =
                    cache.insert(key, RasterImage::from_rgba(RgbaImage::new(2, 2)).unwrap());
                let start = Instant::now();
                let damage = shell.foundry.accept_images(vec![(key, image)], Vec::new());
                let accepted = start.elapsed().as_nanos();
                assert_eq!(damage == Damage::None, consumers == 0);
                if consumers > 0 {
                    prepare(&shell);
                }
                deliveries.push([accepted, start.elapsed().as_nanos()]);
            }
            cases.push(
                json!({"scale":scale,"consumers":consumers, "keys":first.images.len(),
                "hover_ns":hover,"delivery_ns":deliveries}),
            );
        }
    }
    std::fs::write(std::env::var("GUI_BENCH_OUTPUT").unwrap(), serde_json::to_vec(&json!({
        "scope":"Owner work, not raster or presentation latency. Hover columns: input through receipt, reuse check, full enumeration. Delivery columns: accept, accept through receipt when damaged.",
        "cases":cases,
    })).unwrap()).unwrap();
}

#[test]
#[ignore = "owner-side input/resource scheduling experiment; no presentation timing"]
fn resource_dispatch_benchmark() {
    use super::resources;
    use crate::{
        data::storage::Snapshot,
        presentation::shell::{Page, Shell},
    };
    use serde_json::json;
    use std::{hint::black_box, time::Instant};

    let output = std::env::var("GUI_BENCH_OUTPUT").expect("set GUI_BENCH_OUTPUT");
    let mut reports = Vec::new();
    for scale in scales(&[1.0, 1.2]) {
        for events_per_frame in [1, 8, 32] {
            for per_event in [true, false] {
                let mut shell = Shell::new(Some(Snapshot::fixture()), scale as f32).unwrap();
                shell.resize((2560, 1440), 1.0).unwrap();
                shell.set_page(Page::Foundry);
                shell.foundry.update(crate::data::foundry::fixture());
                shell.prepare_paint();
                let viewport = shell.foundry.capture_bounds("foundry.grid").unwrap();
                let mut samples = Vec::new();
                for frame in 0..160 {
                    let start = Instant::now();
                    let mut request_ns = 0;
                    for event in 0..events_per_frame {
                        let x = 30 + ((frame * events_per_frame + event) % 400);
                        let y = viewport.y + 30;
                        black_box(shell.foundry.cursor());
                        black_box(shell.foundry.pointer_move((x as f64, y as f64)));
                        black_box(shell.foundry.cursor());
                        if per_event {
                            let before = Instant::now();
                            black_box(resources::requests(&shell));
                            request_ns += before.elapsed().as_nanos();
                        }
                    }
                    shell.prepare_paint();
                    if !per_event {
                        let before = Instant::now();
                        black_box(resources::requests(&shell));
                        request_ns += before.elapsed().as_nanos();
                    }
                    let total_ns = start.elapsed().as_nanos();
                    if frame >= 20 {
                        samples.push(json!({"total_ns":total_ns, "request_ns":request_ns}));
                    }
                }
                reports.push(json!({"scale":scale, "events_per_frame":events_per_frame,
                    "policy":if per_event { "per-event" } else { "per-frame" },
                    "samples":samples}));
            }
        }
    }
    std::fs::write(output, serde_json::to_vec_pretty(&reports).unwrap()).unwrap();
}
