use std::num::NonZeroU32;
use std::path::Path;
use std::time::Duration;
use std::{rc::Rc, sync::Arc};

use image::ImageFormat;

use crate::presentation::geometry::{Rect, ScreenOutput};
use retinue_frame::sections::{Mount, Sections, Target};
use retinue_render::painter::{CachedFont, load_overlay_font, render_thread_budget, straight_rgba};
use retinue_render::{Key, ink::text::FontBindings};
use retinue_ui::drawing::PixelLayers as Recording;
use retinue_ui::input::{Activation, ControlRegion, Controls, PointerPhase};

use super::overlay_model::{RelicViewState, Scene};
use super::screens::{self, Assets, mock_relic_scene};

pub(super) const LOADING_FRAME_INTERVAL: Duration = Duration::from_nanos(1_000_000_000 / 30);

pub(super) struct Renderer {
    font: Rc<CachedFont>,
    assets: Assets,
    frame: Option<Frame>,
    render_budget: NonZeroU32,
    fonts: FontBindings,
    render_host: retinue_render::RenderHost,
    input: Controls<crate::presentation::geometry::HitTarget>,
}

#[derive(Clone, Debug, PartialEq)]
pub(super) struct FrameKey {
    pub(super) width: u32,
    pub(super) height: u32,
    pub(super) scale: u32,
    pub(super) scene: Scene,
}

pub(super) struct Frame {
    pub(super) key: FrameKey,
    program: Arc<Sections>,
    pub(super) output: Arc<ScreenOutput>,
}

#[derive(Clone, Copy)]
pub(super) enum SurfaceScene<'a> {
    Empty,
    Relic(Duration, bool),
    Ducats(&'a crate::ducats::Scene),
}

#[derive(Default)]
pub(super) struct Programs {
    pub root: Arc<Sections>,
    transient: Arc<Sections>,
    tooltip: Option<Arc<Sections>>,
    controls: Option<(Arc<ScreenOutput>, u32)>,
}

impl Programs {
    pub fn accept(&self, previous: &Self, renderer: &mut Renderer) {
        let same = match (&self.controls, &previous.controls) {
            (None, None) => true,
            (Some((a, sa)), Some((b, sb))) => sa == sb && Arc::ptr_eq(a, b),
            _ => false,
        };
        if !same {
            renderer.publish_controls(self.controls.as_ref());
        }
    }
}

impl Frame {
    #[cfg(test)]
    pub(super) fn contains_surface_point(
        &self,
        target: crate::presentation::geometry::HitTarget,
        position: (f64, f64),
    ) -> bool {
        let scale = f64::from(self.key.scale);
        self.output
            .contains(target, (position.0 * scale, position.1 * scale))
    }
}

impl Renderer {
    pub(super) fn programs(
        &mut self,
        size: (u32, u32),
        scene: SurfaceScene<'_>,
        status: Option<screens::StatusParams<'_>>,
        displayed: &Programs,
    ) -> Result<Programs, String> {
        let mut controls = None;
        let mut tooltip = None;
        let (base, animation) = match scene {
            SurfaceScene::Relic(time, hover) => {
                let f = self
                    .frame
                    .as_ref()
                    .filter(|f| (f.key.width, f.key.height) == size)
                    .ok_or("surface has no matching relic program")?;
                controls = Some((f.output.clone(), f.key.scale));
                (Some(f.program.clone()), Some((time, hover)))
            }
            SurfaceScene::Ducats(scene) => {
                super::ducats::prepare(size, &self.font, &self.assets.ducats, scene);
                let ink = Arc::new(super::ducats::program(
                    &self.assets.ducats,
                    displayed.tooltip.as_deref(),
                    &mut self.fonts,
                ));
                tooltip = Some(ink.clone());
                (Some(ink), None)
            }
            SurfaceScene::Empty => (None, None),
        };
        let drawing = self.transient_ink(size, animation, status);
        let transient = Arc::new(Sections::resolve(
            drawing,
            Some(&displayed.transient),
            &mut self.fonts,
        ));
        let clip = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        let root = Sections::compose(
            base.into_iter()
                .chain([transient.clone()])
                .map(|p| Mount::new(p, (0, 0), clip)),
        );
        Ok(Programs {
            root: Arc::new(root),
            transient,
            tooltip,
            controls,
        })
    }

    fn preview(
        &mut self,
        size: (u32, u32),
        scene: SurfaceScene<'_>,
        status: Option<screens::StatusParams<'_>>,
    ) -> Result<Vec<u8>, String> {
        let length = (size.0 as usize)
            .checked_mul(size.1 as usize)
            .and_then(|n| n.checked_mul(4))
            .ok_or("preview dimensions overflow")?;
        let program = self.programs(size, scene, status, &Programs::default())?;
        self.draw_owned(&program, size, vec![0; length], None, &Default::default())
    }

    fn draw_owned(
        &self,
        program: &Programs,
        size: (u32, u32),
        target: Vec<u8>,
        repair: Option<&retinue_render::damage::Region>,
        products: &retinue_frame::sections::SurfaceProducts,
    ) -> Result<Vec<u8>, String> {
        let mut graph = retinue_render::work::Graph::default();
        let lanes = std::num::NonZeroUsize::new(
            self.render_host.task_threads(self.render_budget).get() as usize,
        )
        .unwrap();
        match program
            .root
            .enqueue_surface(&mut graph, target, size, repair, products, lanes)
        {
            Target::Unchanged(buf) => Ok(buf),
            Target::Pending(mut out) => {
                self.render_host
                    .executor()
                    .submit_frame(graph, || {})
                    .map_err(|e| format!("preview admission: {e:?}"))?
                    .wait()
                    .map_err(|e| format!("preview completion: {e:?}"))?;
                out.take()
                    .ok_or("missing preview pixels")?
                    .map_err(|e| format!("preview render: {e:?}"))
            }
        }
    }
    pub(super) fn load() -> Result<Self, Box<dyn std::error::Error>> {
        let render_host = retinue_render::RenderHost::new(retinue_render::HostPolicy::overlay());
        let assets = Assets::load()?;
        Ok(Self {
            font: Rc::new(load_overlay_font()?),
            assets,
            frame: None,
            render_budget: render_thread_budget(2),
            fonts: Default::default(),
            render_host,
            input: Controls::default(),
        })
    }

    pub(super) fn cache_scene_assets(
        &mut self,
        scene: &crate::relic::Scene,
    ) -> Vec<serde_json::Value> {
        let assets = crate::domain::media::Preparer::default().prepare(scene, || true);
        let issues = assets.issues.clone();
        self.install_scene_assets(assets);
        issues
    }

    pub(super) fn install_scene_assets(&mut self, assets: crate::domain::media::SceneAssets) {
        self.assets.set_relic_assets(assets);
        self.frame = None;
    }

    pub(super) fn prepare_relic_layout(
        &mut self,
        (width, height): (u32, u32),
        scale: u32,
        content: &crate::relic::Scene,
        view: RelicViewState,
    ) -> Result<bool, String> {
        if self.frame.as_ref().is_some_and(|f| {
            let Scene::Relic {
                content: old,
                view: old_view,
            } = &f.key.scene;
            (f.key.width, f.key.height, f.key.scale) == (width, height, scale)
                && *old_view == view
                && old == content
        }) {
            return Ok(false);
        }
        self.prepare_frame_layout(FrameKey {
            width,
            height,
            scale,
            scene: Scene::Relic {
                content: content.clone(),
                view,
            },
        })
    }

    fn prepare_frame_layout(&mut self, key: FrameKey) -> Result<bool, String> {
        ensure_frame(
            &mut self.frame,
            key,
            &self.font,
            &self.assets,
            &mut self.fonts,
        )
    }

    pub(super) fn publish_controls(&mut self, hit_map: Option<&(Arc<ScreenOutput>, u32)>) {
        let Some((output, scale)) = hit_map else {
            self.input.update([]);
            return;
        };
        let scale = *scale as f32;
        self.input.update(output.hit_regions.iter().map(|hit| {
            let mut region = ControlRegion::new(
                hit.target,
                retinue_ui::Bounds::new(
                    hit.bounds.x as f32 / scale,
                    hit.bounds.y as f32 / scale,
                    hit.bounds.width as f32 / scale,
                    hit.bounds.height as f32 / scale,
                ),
            );
            region.input.activation =
                if hit.target == crate::presentation::geometry::HitTarget::Close {
                    Activation::Press
                } else {
                    Activation::None
                };
            region
        }));
    }

    pub(super) fn hit(
        &self,
        position: (f64, f64),
    ) -> Option<crate::presentation::geometry::HitTarget> {
        self.input
            .hit((position.0 as f32, position.1 as f32))
            .copied()
    }

    pub(super) fn move_pointer(
        &mut self,
        position: (f64, f64),
    ) -> Option<crate::presentation::geometry::HitTarget> {
        self.input
            .move_pointer((position.0 as f32, position.1 as f32))
            .copied()
    }

    pub(super) fn pointer(
        &mut self,
        phase: PointerPhase,
        position: (f64, f64),
    ) -> Option<crate::presentation::geometry::HitTarget> {
        self.input
            .pointer(phase, (position.0 as f32, position.1 as f32))
            .activated
    }

    pub(super) fn cancel_pointer(&mut self) {
        self.input.cancel();
    }

    pub(super) fn frame(&self) -> Option<&Frame> {
        self.frame.as_ref()
    }

    pub(super) fn render_host(&self) -> retinue_render::RenderHost {
        self.render_host.clone()
    }

    pub(super) fn render_threads(&self) -> NonZeroU32 {
        self.render_budget
    }

    fn transient_ink(
        &self,
        size: (u32, u32),
        animation: Option<(Duration, bool)>,
        status: Option<screens::StatusParams<'_>>,
    ) -> retinue_ui::drawing::LayeredDrawing {
        let mut recording = Recording::new(size);
        if let (Some(frame), Some((elapsed, hovered))) = (self.frame.as_ref(), animation) {
            screens::draw_animation(
                &mut recording,
                &frame.key.scene,
                &frame.output,
                frame.key.scale,
                elapsed,
            );
            screens::draw_close(
                &mut recording,
                &self.assets,
                &frame.output,
                frame.key.scale,
                hovered,
            );
        }
        if let Some(view) = status {
            recording.section(
                Key::new("warframe.status", 0),
                Rect {
                    width: size.0,
                    height: size.1,
                    ..Rect::default()
                },
            );
            screens::draw_status(&mut recording, &self.font, view);
        }
        recording.finish()
    }
}

pub(crate) fn save_ducat_preview(dimensions: (u32, u32), path: &Path) -> Result<(), String> {
    save_ducat_scene(dimensions, &super::ducats::fixture(dimensions), path)
}

pub(crate) fn save_ducat_loading_preview(
    dimensions: (u32, u32),
    path: &Path,
) -> Result<(), String> {
    let mut scene = super::ducats::fixture(dimensions);
    scene.quote = None;
    save_ducat_scene(dimensions, &scene, path)
}

pub(crate) fn save_ducat_unlisted_preview(
    dimensions: (u32, u32),
    path: &Path,
) -> Result<(), String> {
    let mut scene = super::ducats::fixture(dimensions);
    scene.quote = None;
    scene.listed = false;
    save_ducat_scene(dimensions, &scene, path)
}

fn save_ducat_scene(
    dimensions: (u32, u32),
    scene: &crate::ducats::Scene,
    path: &Path,
) -> Result<(), String> {
    let (width, height) = dimensions;
    let mut renderer = Renderer::load().map_err(|e| e.to_string())?;
    let pixels = renderer.preview(dimensions, SurfaceScene::Ducats(scene), None)?;
    save_preview_image(straight_rgba(&pixels, width, height)?, path)
}

pub(crate) fn save_relic_preview(dimensions: (u32, u32), path: &Path) -> Result<(), String> {
    save_preview_image(
        render_relic_scene_preview(dimensions, &mock_relic_scene(), Duration::ZERO)?,
        path,
    )
}

pub(crate) fn save_relic_scene_preview(
    dimensions: (u32, u32),
    scene: &crate::relic::Scene,
    path: &Path,
) -> Result<(), String> {
    save_preview_image(
        render_relic_scene_preview(dimensions, scene, Duration::ZERO)?,
        path,
    )
}

pub(crate) fn save_relic_loading_preview(
    dimensions: (u32, u32),
    path: &Path,
) -> Result<(), String> {
    save_preview_image(
        render_relic_loading_preview(dimensions, Duration::from_millis(750))?,
        path,
    )
}

pub(crate) fn save_relic_suggestions_preview(
    dimensions: (u32, u32),
    path: &Path,
) -> Result<(), String> {
    let scene = crate::relic::suggestion_fixture()?;
    save_preview_image(
        render_relic_scene_preview(dimensions, &scene, Duration::ZERO)?,
        path,
    )
}

pub(crate) fn save_notification_preview(dimensions: (u32, u32), path: &Path) -> Result<(), String> {
    save_preview_image(render_notification_preview(dimensions)?, path)
}

pub(crate) fn render_relic_loading_preview(
    dimensions: (u32, u32),
    elapsed: Duration,
) -> Result<image::RgbaImage, String> {
    render_relic_scene_preview(dimensions, &crate::relic::Scene::Reading, elapsed)
}

pub(crate) fn render_relic_suggestions_preview(
    dimensions: (u32, u32),
    elapsed: Duration,
) -> Result<image::RgbaImage, String> {
    let scene = crate::relic::suggestion_fixture()?;
    let item_count = match &scene {
        crate::relic::Scene::Suggestions(suggestions) => suggestions.items.len(),
        _ => 0,
    };
    let offset = suggestion_preview_offset(item_count, elapsed);
    render_relic_scene_preview_with_view(
        dimensions,
        &scene,
        elapsed,
        RelicViewState {
            suggestion_offset: offset,
            interaction_active: true,
        },
    )
}

fn render_relic_scene_preview(
    dimensions: (u32, u32),
    scene: &crate::relic::Scene,
    elapsed: Duration,
) -> Result<image::RgbaImage, String> {
    render_relic_scene_preview_with_view(
        dimensions,
        scene,
        elapsed,
        RelicViewState {
            suggestion_offset: 0,
            interaction_active: false,
        },
    )
}

fn render_relic_scene_preview_with_view(
    dimensions: (u32, u32),
    scene: &crate::relic::Scene,
    elapsed: Duration,
    view: RelicViewState,
) -> Result<image::RgbaImage, String> {
    let (width, height) = dimensions;
    let mut renderer =
        Renderer::load().map_err(|error| format!("could not load overlay renderer: {error}"))?;
    let _ = renderer.cache_scene_assets(scene);
    renderer.prepare_frame_layout(FrameKey {
        width,
        height,
        scale: 1,
        scene: Scene::Relic {
            content: scene.clone(),
            view,
        },
    })?;
    let overlay = renderer.preview(dimensions, SurfaceScene::Relic(elapsed, false), None)?;
    straight_rgba(&overlay, width, height)
}

fn suggestion_preview_offset(item_count: usize, elapsed: Duration) -> usize {
    const STEPS: [usize; 4] = [0, 2, 4, 2];
    let step = (elapsed.as_secs() as usize) % STEPS.len();
    STEPS[step].min(super::overlay_model::max_suggestion_offset(item_count))
}

fn render_notification_preview(dimensions: (u32, u32)) -> Result<image::RgbaImage, String> {
    let mut renderer =
        Renderer::load().map_err(|error| format!("could not load overlay renderer: {error}"))?;
    let surface = renderer.preview(
        (screens::STATUS_WIDTH, screens::STATUS_HEIGHT),
        SurfaceScene::Empty,
        Some(screens::StatusParams {
            scale: 1,
            origin: (0, 0),
            daemon: concat!("retinue-daemon ", env!("CARGO_PKG_VERSION"), " - connected"),
            player: "Warframe running (pid 12345)",
            detail: "retinue warframe companion hud hide",
        }),
    )?;

    let (width, height) = dimensions;
    let mut output = vec![0; (width * height * 4) as usize];
    blit_surface(
        SurfaceMut {
            pixels: &mut output,
            width,
            height,
        },
        Surface {
            pixels: &surface,
            width: screens::STATUS_WIDTH,
            height: screens::STATUS_HEIGHT,
        },
        (screens::STATUS_INSET, screens::STATUS_INSET),
    );
    straight_rgba(&output, width, height)
}

fn save_preview_image(output: image::RgbaImage, path: &Path) -> Result<(), String> {
    output
        .save_with_format(path, ImageFormat::Png)
        .map_err(|error| format!("could not write {}: {error}", path.display()))?;
    Ok(())
}

struct Surface<'a> {
    pixels: &'a [u8],
    width: u32,
    height: u32,
}

struct SurfaceMut<'a> {
    pixels: &'a mut [u8],
    width: u32,
    height: u32,
}

fn blit_surface(target: SurfaceMut<'_>, source: Surface<'_>, origin: (u32, u32)) {
    let copy_width = source.width.min(target.width.saturating_sub(origin.0));
    let copy_height = source.height.min(target.height.saturating_sub(origin.1));
    for row in 0..copy_height {
        let source_start = (row * source.width * 4) as usize;
        let target_start = (((origin.1 + row) * target.width + origin.0) * 4) as usize;
        let bytes = (copy_width * 4) as usize;
        target.pixels[target_start..target_start + bytes]
            .copy_from_slice(&source.pixels[source_start..source_start + bytes]);
    }
}

fn ensure_frame(
    cache: &mut Option<Frame>,
    key: FrameKey,
    font: &Rc<CachedFont>,
    assets: &Assets,
    fonts: &mut FontBindings,
) -> Result<bool, String> {
    if cache.as_ref().is_some_and(|cached| cached.key == key) {
        return Ok(false);
    }

    key.width
        .checked_mul(key.height)
        .and_then(|pixels| pixels.checked_mul(4))
        .and_then(|bytes| usize::try_from(bytes).ok())
        .ok_or_else(|| "relic frame dimensions overflow".to_owned())?;
    let mut recording = Recording::new((key.width, key.height));
    let output = screens::draw_static(&mut recording, font, assets, &key.scene, key.scale);
    let drawing = recording.finish();
    let program = Arc::new(Sections::resolve(
        drawing,
        cache.as_ref().map(|f| f.program.as_ref()),
        fonts,
    ));
    *cache = Some(Frame {
        program,
        key,
        output: Arc::new(output),
    });
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::damage::{Damage, RepaintTracker};

    fn reading_key(size: (u32, u32), scale: u32) -> FrameKey {
        FrameKey {
            width: size.0,
            height: size.1,
            scale,
            scene: Scene::Relic {
                content: crate::relic::Scene::Reading,
                view: RelicViewState {
                    suggestion_offset: 0,
                    interaction_active: false,
                },
            },
        }
    }

    fn overlapping_status(scale: u32, pulse: Rect) -> screens::StatusParams<'static> {
        screens::StatusParams {
            scale,
            origin: (pulse.x / scale, pulse.y / scale),
            daemon: "DEV | retinue-daemon connected",
            player: "Warframe running",
            detail: "relic rewards",
        }
    }

    #[test]
    fn retained_relic_and_kiosk_paint_directly_and_only_presentation_changes_hits() {
        let size = (1280, 720);
        let mut renderer = Renderer::load().unwrap();
        renderer
            .prepare_relic_layout(
                size,
                1,
                &crate::relic::suggestion_fixture().unwrap(),
                RelicViewState {
                    suggestion_offset: 0,
                    interaction_active: true,
                },
            )
            .unwrap();
        let close = renderer.frame().unwrap().output.close_bounds().unwrap();
        let point = (f64::from(close.x) + 1., f64::from(close.y) + 1.);
        let mut displayed = Programs::default();
        let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
        let mut kiosk = super::super::ducats::fixture(size);
        for step in 0..5 {
            let scene = match step {
                0 | 1 => SurfaceScene::Relic(Duration::ZERO, step == 1),
                2 | 3 => {
                    if step == 3 {
                        kiosk.hover.price_label[1] += 12.;
                        kiosk.hover.price_label[3] += 12.;
                    }
                    SurfaceScene::Ducats(&kiosk)
                }
                _ => SurfaceScene::Empty,
            };
            let candidate = renderer.programs(size, scene, None, &displayed).unwrap();
            assert_eq!(renderer.hit(point).is_some(), matches!(step, 1 | 2));
            let repair = displayed.root.changes(&candidate.root).regions(size);
            assert!(!repair.is_empty(), "step {step}");
            let mut graph = retinue_render::work::Graph::default();
            let Target::Pending(mut out) = candidate.root.enqueue(
                &mut graph,
                pixels,
                size,
                Some(&repair),
                &Default::default(),
                std::num::NonZeroUsize::MIN,
            ) else {
                panic!("expected repair");
            };
            assert_eq!(
                graph.task_count(),
                1,
                "no image required by the authored content"
            );
            renderer
                .render_host
                .executor()
                .submit_frame(graph, || {})
                .unwrap()
                .wait()
                .unwrap();
            pixels = out.take().unwrap().unwrap();
            assert!(
                pixels == renderer.preview(size, scene, None).unwrap(),
                "partial vs full at step {step}"
            );
            if step == 4 {
                assert!(pixels.iter().all(|b| *b == 0));
            } else {
                assert!(pixels.chunks_exact(4).any(|p| p[3] != 0));
            }
            candidate.accept(&displayed, &mut renderer);
            displayed = candidate;
            assert_eq!(renderer.hit(point).is_some(), step < 2);
        }
    }

    #[test]
    fn issued_relic_and_tooltip_keep_their_inputs_after_the_ui_drops() {
        let size = (1280, 720);
        for relic in [false, true] {
            let mut renderer = Renderer::load().unwrap();
            if relic {
                renderer.prepare_frame_layout(reading_key(size, 1)).unwrap();
            }
            let tooltip = super::super::ducats::fixture(size);
            let scene = if relic {
                SurfaceScene::Relic(Duration::from_millis(350), false)
            } else {
                SurfaceScene::Ducats(&tooltip)
            };
            let expected = renderer.preview(size, scene, None).unwrap();
            assert!(expected.chunks_exact(4).any(|p| p[3] != 0));
            let program = renderer
                .programs(size, scene, None, &Programs::default())
                .unwrap();
            let executor = renderer.render_host.executor();
            let mut graph = retinue_render::work::Graph::default();
            let Target::Pending(mut out) = program.root.enqueue_surface(
                &mut graph,
                vec![0; expected.len()],
                size,
                None,
                &Default::default(),
                std::num::NonZeroUsize::MIN,
            ) else {
                panic!("a visible scene must produce a target")
            };
            drop(program);
            drop(renderer);
            executor.submit_frame(graph, || {}).unwrap().wait().unwrap();
            let pixels = out.take().unwrap().unwrap();
            assert!(
                pixels == expected,
                "late issue changed the output (relic={relic})"
            );
        }
    }

    #[test]
    fn rotating_slots_repair_loading_tooltip_motion_and_hud_against_full_replay() {
        use retinue_frame::surface::mapped::Mapped;
        use retinue_ui::presentation_buffers::mapped::SurfaceInk;
        for (size, scale) in [((1920, 1080), 1), ((2560, 1440), 2)] {
            let mut renderer = Renderer::load().unwrap();
            let mut displayed = Programs::default();
            let mut mapped = Mapped::default();
            let mut buffers = vec![vec![0x71; (size.0 * size.1 * 4) as usize]; 3];
            let mut partial = false;
            let mut visible = None;
            let key = reading_key(size, scale);
            for step in 0..21 {
                if step == 6 {
                    renderer.install_scene_assets(Default::default());
                }
                renderer.prepare_frame_layout(key.clone()).unwrap();
                let pulse = renderer.frame().unwrap().output.animation_bounds.unwrap();
                let mut tooltip = super::super::ducats::fixture(size);
                for n in [0, 2] {
                    tooltip.hover.panel[n] += step as f32 * 9.;
                    tooltip.hover.price_label[n] += step as f32 * 9.;
                }
                tooltip.listed = step < 14;
                let scene = match step {
                    0..=9 => SurfaceScene::Relic(Duration::from_millis(step as u64 * 137), false),
                    10..=17 => SurfaceScene::Ducats(&tooltip),
                    18 | 19 => SurfaceScene::Empty,
                    _ => SurfaceScene::Relic(Duration::ZERO, false),
                };
                let status = || {
                    (2..12)
                        .contains(&step)
                        .then(|| overlapping_status(scale, pulse))
                };
                let candidate = renderer
                    .programs(size, scene, status(), &displayed)
                    .unwrap();
                let expected = renderer.preview(size, scene, status()).unwrap();
                let slot = [0, 1, 0, 2, 1][step % 5];
                let plan = mapped
                    .resolve(
                        size,
                        SurfaceInk(candidate.root.clone(), [0; 4]),
                        SurfaceInk::changes,
                    )
                    .map(|bind| bind(slot));
                if let Some(plan) = plan {
                    partial |= plan.repair().area() < u64::from(size.0) * u64::from(size.1);
                    let done = plan
                        .issue(|_, repair, dst| {
                            buffers[*dst] = renderer.draw_owned(
                                &candidate,
                                size,
                                std::mem::take(&mut buffers[*dst]),
                                Some(repair),
                                &Default::default(),
                            )?;
                            Ok::<_, String>(())
                        })
                        .ok()
                        .unwrap();
                    mapped.present(done, |_| Ok::<_, ()>(())).unwrap();
                    visible = Some(slot);
                }
                let (byte, delta) = buffers[visible.expect("first frame must present")]
                    .iter()
                    .zip(&expected)
                    .enumerate()
                    .map(|(i, (a, b))| (i, a.abs_diff(*b)))
                    .max_by_key(|v| v.1)
                    .unwrap();
                // Clipping a native analytic edge can round its coverage by one.
                assert!(
                    delta <= 1,
                    "step={step} scale={scale} byte={byte} delta={delta}"
                );
                candidate.accept(&displayed, &mut renderer);
                displayed = candidate;
            }
            assert!(partial, "test did not exercise partial repaint");
        }
    }

    #[test]
    fn mismatched_relic_program_is_rejected_before_native_issue() {
        let mut renderer = Renderer::load().unwrap();
        let size = (1920, 1080);
        for prepare in [false, true] {
            if prepare {
                renderer
                    .prepare_frame_layout(reading_key((1280, 720), 1))
                    .unwrap();
            }
            assert!(
                renderer
                    .programs(
                        size,
                        SurfaceScene::Relic(Duration::ZERO, false),
                        None,
                        &Programs::default()
                    )
                    .is_err()
            );
        }
    }

    #[test]
    fn suggestion_preview_scrolls_complete_rows() {
        assert_eq!(suggestion_preview_offset(8, Duration::ZERO), 0);
        assert_eq!(suggestion_preview_offset(8, Duration::from_secs(1)), 2);
        assert_eq!(suggestion_preview_offset(8, Duration::from_secs(2)), 4);
        assert_eq!(suggestion_preview_offset(8, Duration::from_secs(3)), 2);
        assert_eq!(suggestion_preview_offset(5, Duration::from_secs(2)), 2);
    }

    #[test]
    fn unchanged_relic_layout_reuses_its_program_without_requiring_a_raster() {
        let mut renderer = Renderer::load().unwrap();
        let key = FrameKey {
            width: 2560,
            height: 1440,
            scale: 1,
            scene: Scene::Relic {
                content: mock_relic_scene(),
                view: RelicViewState {
                    suggestion_offset: 0,
                    interaction_active: false,
                },
            },
        };

        assert!(renderer.prepare_frame_layout(key.clone()).unwrap());
        let cached = renderer.frame().unwrap().program.clone();
        assert!(!renderer.prepare_frame_layout(key.clone()).unwrap());
        assert!(Arc::ptr_eq(&cached, &renderer.frame().unwrap().program));
        assert!(renderer.frame().unwrap().output.animation_bounds.is_none());
        renderer.frame = None;
        assert!(renderer.prepare_frame_layout(key).unwrap());
        assert!(!Arc::ptr_eq(&cached, &renderer.frame().unwrap().program));

        let reading = FrameKey {
            width: 2560,
            height: 1440,
            scale: 1,
            scene: Scene::Relic {
                content: crate::relic::Scene::Reading,
                view: RelicViewState {
                    suggestion_offset: 0,
                    interaction_active: false,
                },
            },
        };
        assert!(renderer.prepare_frame_layout(reading).unwrap());
        assert!(renderer.frame().unwrap().output.animation_bounds.is_some());
    }

    #[test]
    fn completed_frames_are_stable_and_close_hover_only_changes_close_pixels() {
        let mut renderer = Renderer::load().unwrap();
        for (size, content) in [
            ((1920, 1080), mock_relic_scene()),
            ((1920, 1080), crate::relic::suggestion_fixture().unwrap()),
            ((3840, 2160), crate::relic::suggestion_fixture().unwrap()),
        ] {
            let view = RelicViewState {
                suggestion_offset: 0,
                interaction_active: true,
            };
            renderer
                .prepare_relic_layout(size, 1, &content, view)
                .unwrap();
            let frame = renderer.frame().unwrap();
            let base = frame.program.clone();
            assert!(frame.output.animation_bounds.is_none());
            let close = frame.output.close_bounds();
            let idle = renderer
                .preview(size, SurfaceScene::Relic(Duration::ZERO, false), None)
                .unwrap();
            let mut surface = idle.clone();
            let bank = Default::default();
            for hovered in [true, false] {
                assert!(
                    !renderer
                        .prepare_relic_layout(size, 1, &content, view)
                        .unwrap()
                );
                let scene = SurfaceScene::Relic(Duration::from_secs(1), hovered);
                let repair = close.map(Into::into).unwrap_or_default();
                let candidate = renderer
                    .programs(size, scene, None, &Programs::default())
                    .unwrap();
                surface = renderer
                    .draw_owned(&candidate, size, surface, Some(&repair), &bank)
                    .unwrap();
                assert!(surface == renderer.preview(size, scene, None).unwrap());
                assert_eq!(surface != idle, hovered && close.is_some());
                assert!(Arc::ptr_eq(&base, &renderer.frame().unwrap().program));
            }
        }
    }

    #[test]
    fn suggestion_frame_exposes_rendered_hit_regions() {
        let mut renderer = Renderer::load().unwrap();
        let content = crate::relic::suggestion_fixture().unwrap();
        renderer
            .prepare_frame_layout(FrameKey {
                width: 2560,
                height: 1440,
                scale: 1,
                scene: Scene::Relic {
                    content,
                    view: RelicViewState {
                        suggestion_offset: 0,
                        interaction_active: true,
                    },
                },
            })
            .unwrap();

        let output = &renderer.frame().unwrap().output;
        assert!(output.contains(
            crate::presentation::geometry::HitTarget::Content,
            (2060.0, 20.0)
        ));
        assert!(output.contains(
            crate::presentation::geometry::HitTarget::Close,
            (2503.0, 30.0)
        ));
        assert!(output.contains(
            crate::presentation::geometry::HitTarget::Scroll,
            (2062.0, 66.0)
        ));
        assert!(!output.contains(
            crate::presentation::geometry::HitTarget::Content,
            (2059.0, 20.0)
        ));
    }

    #[test]
    fn scaled_suggestion_frame_accepts_surface_coordinates() {
        let mut renderer = Renderer::load().unwrap();
        for scale in [1, 2] {
            renderer
                .prepare_frame_layout(FrameKey {
                    width: 1280 * scale,
                    height: 720 * scale,
                    scale,
                    scene: Scene::Relic {
                        content: crate::relic::suggestion_fixture().unwrap(),
                        view: RelicViewState {
                            suggestion_offset: 0,
                            interaction_active: true,
                        },
                    },
                })
                .unwrap();
            let shown = renderer
                .programs(
                    (1280 * scale, 720 * scale),
                    SurfaceScene::Relic(Duration::ZERO, false),
                    None,
                    &Programs::default(),
                )
                .unwrap();
            shown.accept(&Programs::default(), &mut renderer);
            let frame = renderer.frame().unwrap();
            for region in &frame.output.hit_regions {
                let bounds = region.bounds;
                let divisor = f64::from(scale);
                let center = (
                    (f64::from(bounds.x) + f64::from(bounds.width) / 2.0) / divisor,
                    (f64::from(bounds.y) + f64::from(bounds.height) / 2.0) / divisor,
                );
                assert!(
                    frame.contains_surface_point(region.target, center),
                    "scale={scale}"
                );
                let outside = (f64::from(bounds.x + bounds.width) / divisor, center.1);
                assert!(!frame.contains_surface_point(region.target, outside));
            }
            let close = frame
                .output
                .hit_regions
                .iter()
                .find(|region| region.target == crate::presentation::geometry::HitTarget::Close)
                .unwrap()
                .bounds;
            let center = (
                (close.x as f64 + close.width as f64 * 0.5) / scale as f64,
                (close.y as f64 + close.height as f64 * 0.5) / scale as f64,
            );
            assert_eq!(
                renderer.hit(center),
                Some(crate::presentation::geometry::HitTarget::Close)
            );
            assert_eq!(
                renderer.pointer(
                    PointerPhase::Down(retinue_ui::input::Button::Primary),
                    center
                ),
                Some(crate::presentation::geometry::HitTarget::Close)
            );
            renderer.cancel_pointer();
            assert_eq!(
                renderer.pointer(PointerPhase::Up(retinue_ui::input::Button::Primary), center),
                None
            );
        }
    }

    #[test]
    fn status_panel_can_be_composited_over_contextual_scene() {
        let canvas = Renderer::load()
            .unwrap()
            .preview(
                (600, 180),
                SurfaceScene::Empty,
                Some(screens::StatusParams {
                    scale: 1,
                    origin: (24, 24),
                    daemon: "DEV | retinue-daemon connected",
                    player: "Warframe running (pid 12345)",
                    detail: "DBWIN on | dbg 8 | relic rewards",
                }),
            )
            .unwrap();
        assert_eq!(pixel(&canvas, 600, 12, 12), [0, 0, 0, 0]);
        assert!(pixel(&canvas, 600, 40, 40)[3] > 0);
        assert_eq!(pixel(&canvas, 600, 580, 160), [0, 0, 0, 0]);
    }

    #[test]
    fn status_text_updates_without_recreating_renderer() {
        let mut renderer = Renderer::load().unwrap();
        let mut paint = |detail| {
            renderer
                .preview(
                    (600, 180),
                    SurfaceScene::Empty,
                    Some(screens::StatusParams {
                        scale: 1,
                        origin: (24, 24),
                        daemon: "DEV | retinue-daemon connected",
                        player: "Warframe running (pid 12345)",
                        detail,
                    }),
                )
                .unwrap()
        };
        let stopped = paint("DBWIN off | dbg 0 | relic none");
        assert_ne!(paint("DBWIN on | dbg 4498 | relic suggestions"), stopped);
        assert_eq!(paint("DBWIN off | dbg 0 | relic none"), stopped);
    }

    #[test]
    fn queued_thread_counts_match_relic_frames() {
        for (width, height) in [(1920, 1080), (2560, 1440)] {
            let mut reference = None;
            for threads in [1, 2, 3, 4, 6, 8] {
                let mut renderer = Renderer::load().unwrap();
                renderer.render_budget = NonZeroU32::new(threads).unwrap();
                renderer
                    .prepare_frame_layout(FrameKey {
                        width,
                        height,
                        scale: 1,
                        scene: Scene::Relic {
                            content: mock_relic_scene(),
                            view: RelicViewState {
                                suggestion_offset: 0,
                                interaction_active: false,
                            },
                        },
                    })
                    .unwrap();
                let pixels = renderer
                    .preview(
                        (width, height),
                        SurfaceScene::Relic(Duration::ZERO, false),
                        None,
                    )
                    .unwrap();
                if let Some(reference) = &reference {
                    assert!(
                        &pixels == reference,
                        "pixel mismatch: size {width}x{height}, threads {threads}"
                    );
                } else {
                    reference = Some(pixels);
                }
            }
        }
    }

    #[test]
    #[ignore = "make bench BENCH_SUITE=wf-tooltip"]
    fn tooltip_publication_benchmark() {
        let mut cases = Vec::new();
        for size in [(1920, 1080), (2560, 1440)] {
            for name in ["unchanged", "translate", "price-update", "toggle-price"] {
                if !crate::render_bench::selected(name) {
                    continue;
                }
                cases.push(crate::render_bench::measure(
                    name,
                    size,
                    1.0,
                    || {
                        let renderer = Renderer::load().unwrap();
                        let a = super::super::ducats::fixture(size);
                        let mut b = a.clone();
                        match name {
                            "translate" => {
                                for n in [0, 2] {
                                    b.hover.panel[n] += 36.0;
                                    b.hover.price_label[n] += 36.0;
                                }
                            }
                            "price-update" => b.quote.as_mut().unwrap().lowest_sell = Some(9),
                            "toggle-price" => b.listed = false,
                            "unchanged" => {}
                            _ => unreachable!(),
                        }
                        (renderer, [a, b], Programs::default())
                    },
                    |(renderer, states, displayed), index| {
                        let candidate = renderer.programs(
                            size,
                            SurfaceScene::Ducats(&states[index % 2]),
                            None,
                            displayed,
                        ).unwrap();
                        std::hint::black_box(displayed.root.changes(&candidate.root));
                        *displayed = candidate;
                    },
                    |_| serde_json::json!({"scale_kind": "buffer scale; fixture fits output dimensions"}),
                ));
            }
        }
        crate::render_bench::report_with_scope(
            "wf-tooltip",
            cases,
            "Kiosk state to mounted programs and displayed ink delta. Excludes game reads, daemon, rasterization, buffer repair and presentation. Unchanged is a repeated preparation, not an idle frame.",
        );
    }

    #[test]
    #[ignore = "make bench-overlays"]
    fn overlay_benchmark() {
        let mut cases = Vec::new();
        for size in [(1920, 1080), (2560, 1440), (3840, 2160)] {
            let mut names = [
                "loading-buffer-cycle",
                "static-full-repaint",
                "scene-change",
                "suggestion-scroll",
            ];
            if std::env::var_os("RETINUE_BENCH_REVERSE").is_some() {
                names.reverse();
            }
            for name in names
                .into_iter()
                .filter(|n| crate::render_bench::selected(n))
            {
                let cycling = name == "loading-buffer-cycle";
                cases.push(crate::render_bench::measure(name, size, 1.0, || {
                    let mut renderer = Renderer::load().unwrap();
                    renderer.render_budget = crate::render_bench::render_threads();
                    let buffers = vec![vec![0; (size.0 * size.1 * 4) as usize]; if cycling {3} else {1}];
                    let mut repaint = RepaintTracker::default();
                    for _ in &buffers { repaint.add_buffer(); }
                    let content = if name == "suggestion-scroll" { crate::relic::suggestion_fixture().unwrap() } else { mock_relic_scene() };
                    (renderer, Programs::default(), retinue_frame::sections::SurfaceProducts::default(), buffers, repaint, content)
                }, |(renderer, displayed, bank, buffers, repaint, content), index| {
                    let scene = if cycling || (name == "scene-change" && index % 2 == 1) {
                        &crate::relic::Scene::Reading
                    } else { &*content };
                    let view = RelicViewState {
                        suggestion_offset: if name == "suggestion-scroll" { (index % 2) * 2 } else { 0 },
                        interaction_active: name == "suggestion-scroll",
                    };
                    renderer.prepare_relic_layout(size,1,scene,view).unwrap();
                    let candidate = renderer.programs(size, SurfaceScene::Relic(Duration::from_millis(index as u64 * 33), false), None, displayed).unwrap();
                    repaint.invalidate(displayed.root.changes(&candidate.root));
                    if !cycling { repaint.invalidate(Damage::Full); }
                    let slot = index % buffers.len();
                    if let Some(plan) = repaint.plan(slot,size) {
                        buffers[slot] = renderer.draw_owned(&candidate,size,std::mem::take(&mut buffers[slot]),Some(&plan.repair),bank).unwrap();
                        repaint.submitted(slot, plan.ticket);
                    }
                    candidate.accept(displayed, renderer);
                    *displayed = candidate;
                }, |(renderer, _, bank, buffers, _, _)| serde_json::json!({
                    "optional_pixel_bytes": bank.optional_pixel_bytes(),
                    "canvas_bytes": buffers.iter().map(Vec::len).sum::<usize>(),
                    "buffer_count": buffers.len(), "final_pixels": crate::render_bench::pixel_fingerprint(&buffers[0]),
                    "render_threads": renderer.render_host.task_threads(renderer.render_budget).get(),
                    "assets": "embedded UI and fixture; no daemon assets",
                    "scale_kind": "buffer scale; layout uses output dimensions"
                })));
            }
        }
        crate::render_bench::report_with_scope(
            "warframe",
            cases,
            "Fixture edit through program resolution, repair planning, admission and native completion into owned buffers. Excludes game, Wayland and scanout.",
        );
    }

    fn pixel(canvas: &[u8], width: u32, x: u32, y: u32) -> [u8; 4] {
        let offset = ((y * width + x) * 4) as usize;
        canvas[offset..offset + 4].try_into().unwrap()
    }
}
