use std::num::NonZeroU32;
use std::path::Path;
use std::time::Duration;
use std::{cell::RefCell, rc::Rc, sync::Arc};

use image::ImageFormat;

use crate::presentation::geometry::{Rect, ScreenOutput};
use retinue_render::Key;
use retinue_render::painter::{
    CachedFont, Painter, load_overlay_font, render_thread_budget, straight_rgba,
};
use retinue_ui::input::{Activation, ControlRegion, Controls, PointerPhase};
use retinue_ui::{drawing::PixelLayers as Recording, runtime::ViewSurface as PaintSurface};

use super::overlay_model::{RelicViewState, Scene};
use super::screens::{self, Assets, mock_relic_scene};

pub(super) const LOADING_FRAME_INTERVAL: Duration = Duration::from_nanos(1_000_000_000 / 30);

pub(super) struct Renderer {
    font: Rc<CachedFont>,
    assets: Assets,
    frame: Option<Frame>,
    render_budget: NonZeroU32,
    static_paint: PaintSurface,
    transient_paint: RefCell<PaintSurface>,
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
    image: Arc<std::sync::OnceLock<Arc<retinue_render::painter::RasterImage>>>,
    pub(super) output: ScreenOutput,
    content: Rect,
    #[cfg(test)]
    render_threads: u32,
}

#[derive(Clone, Copy)]
pub(super) enum SurfaceScene<'a> {
    Empty,
    Relic(Duration, bool),
    Ducats(&'a crate::ducats::Scene),
}

impl Frame {
    fn image(&self) -> &Arc<retinue_render::painter::RasterImage> {
        self.image.get().expect("relic raster completed")
    }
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

    #[cfg(test)]
    fn restore(&self, target: &mut [u8], bounds: Rect) {
        if bounds.width == self.key.width && bounds.height == self.key.height {
            target.copy_from_slice(self.image().bgra());
            return;
        }
        let stride = self.key.width as usize * 4;
        let row_bytes = bounds.width as usize * 4;
        let x = bounds.x as usize * 4;
        for row in bounds.y as usize..(bounds.y + bounds.height) as usize {
            let start = row * stride + x;
            target[start..start + row_bytes]
                .copy_from_slice(&self.image().bgra()[start..start + row_bytes]);
        }
    }
}

impl Renderer {
    pub(super) fn maintenance_deadline(&self) -> Option<std::time::Instant> {
        self.render_host.maintenance_deadline()
    }

    pub(super) fn maintain(&self, now: std::time::Instant) {
        self.render_host.maintain(now);
    }

    pub(super) fn load() -> Result<Self, Box<dyn std::error::Error>> {
        let render_host = retinue_render::RenderHost::new(retinue_render::HostPolicy::overlay());
        let mut assets = Assets::load()?;
        assets.ducats.set_render_host(render_host.clone());
        let mut static_paint = PaintSurface::default();
        static_paint.set_render_host(render_host.clone());
        let mut transient_paint = PaintSurface::default();
        transient_paint.set_render_host(render_host.clone());
        Ok(Self {
            font: Rc::new(load_overlay_font()?),
            assets,
            frame: None,
            render_budget: render_thread_budget(2),
            static_paint,
            transient_paint: RefCell::new(transient_paint),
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
        self.input.update([]);
    }

    pub(super) fn prepare_frame(&mut self, key: FrameKey) -> Result<bool, String> {
        let changed = self.prepare_frame_layout(key)?;
        let cached = self.frame.as_mut().unwrap();
        if cached.image.get().is_none() {
            let size = (cached.key.width, cached.key.height);
            let host = self.static_paint.render_host();
            let _pass = host.begin_pass(0);
            let repair = Rect {
                width: size.0,
                height: size.1,
                ..Rect::default()
            };
            self.static_paint.prepare_rasters(&repair.into());
            let pass = host.begin_frame(self.render_budget);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            let mut painter = Painter::with_threads(&mut pixels, size.0, size.1, pass.threads())
                .map_err(|error| error.to_string())?;
            self.static_paint
                .draw_prepared(&mut painter, repair, |_, _| {});
            #[cfg(test)]
            {
                cached.render_threads = painter.thread_count();
            }
            painter.finish().map_err(|error| error.to_string())?;
            let image = Arc::new(
                retinue_render::painter::RasterImage::from_bgra(pixels, size.0, size.1)
                    .map_err(|error| error.to_string())?,
            );
            let _ = cached.image.set(image);
        }
        Ok(changed)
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
        let changed = ensure_frame(
            &mut self.frame,
            key,
            &self.font,
            &self.assets,
            &mut self.static_paint,
        )?;
        if changed {
            let frame = self.frame.as_ref().unwrap();
            let scale = frame.key.scale as f32;
            self.input
                .update(frame.output.hit_regions.iter().map(|hit| {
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
        Ok(changed)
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

    pub(super) fn paint_surface(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        repair: impl Into<retinue_render::damage::Region>,
        scene: SurfaceScene<'_>,
        status: Option<screens::StatusParams<'_>>,
    ) -> Result<(), String> {
        self.prepare_surface(size, scene, status)?;
        self.paint_prepared(pixels, size, repair, scene)
    }

    pub(super) fn prepare_surface(
        &self,
        size: (u32, u32),
        surface: SurfaceScene<'_>,
        status: Option<screens::StatusParams<'_>>,
    ) -> Result<retinue_render::surface::Snapshot, String> {
        let mut scene =
            retinue_render::surface::Snapshot::new(size, retinue_render::Color::rgba(0, 0, 0, 0));
        let animation = match surface {
            SurfaceScene::Relic(elapsed, hovered) => {
                let frame = self
                    .frame()
                    .filter(|f| (f.key.width, f.key.height) == size)
                    .ok_or("surface has no matching relic frame")?;
                self.static_paint.record_surface(&mut scene);
                Some((elapsed, hovered))
            }
            SurfaceScene::Ducats(tooltip) => {
                super::ducats::prepare(size, &self.font, &self.assets.ducats, tooltip);
                super::ducats::record_surface(&self.assets.ducats, &mut scene);
                None
            }
            SurfaceScene::Empty => None,
        };
        self.prepare_transients(size, animation, status)?;
        self.transient_paint.borrow().record_surface(&mut scene);
        Ok(scene)
    }

    pub(super) fn paint_prepared(
        &self,
        pixels: &mut [u8],
        size: (u32, u32),
        repair: impl Into<retinue_render::damage::Region>,
        scene: SurfaceScene<'_>,
    ) -> Result<(), String> {
        let length = size
            .0
            .checked_mul(size.1)
            .and_then(|pixels| pixels.checked_mul(4))
            .and_then(|bytes| usize::try_from(bytes).ok());
        if length != Some(pixels.len()) {
            return Err("surface dimensions do not match buffer".to_owned());
        }
        let repair = repair.into().intersection(Rect {
            x: 0,
            y: 0,
            width: size.0,
            height: size.1,
        });
        if repair.is_empty() {
            return Ok(());
        }
        let _pass = self.render_host.begin_pass(0);
        self.prepare_rasters(&repair, scene);
        let frame = self.surface_frame();
        let mut painter = Painter::with_threads(pixels, size.0, size.1, frame.threads())
            .map_err(|error| error.to_string())?;
        painter.repair(&repair);
        self.draw_surface(&mut painter, &repair, scene)?;
        painter.finish().map_err(|error| error.to_string())
    }

    pub(super) fn surface_frame(&self) -> retinue_render::RenderPass {
        self.render_host.begin_frame(self.render_budget)
    }

    pub(super) fn render_host(&self) -> retinue_render::RenderHost {
        self.render_host.clone()
    }

    pub(super) fn render_threads(&self) -> NonZeroU32 {
        self.render_budget
    }

    pub(super) fn prepare_rasters(
        &self,
        repair: &retinue_render::damage::Region,
        scene: SurfaceScene<'_>,
    ) {
        if let SurfaceScene::Ducats(_) = scene {
            super::ducats::prepare_rasters(&self.assets.ducats, repair);
        }
        self.transient_paint.borrow_mut().prepare_rasters(repair);
    }

    pub(super) fn draw_surface<'a>(
        &'a self,
        painter: &mut Painter<'a>,
        repair: &retinue_render::damage::Region,
        scene: SurfaceScene<'_>,
    ) -> Result<(), String> {
        if let SurfaceScene::Relic(..) = scene {
            let cache = self
                .frame()
                .filter(|frame| {
                    (frame.key.width, frame.key.height) == (painter.width(), painter.height())
                })
                .ok_or("surface has no matching relic frame")?;
            let c = cache.content;
            // Partition the restore: transparent exterior, exact cached interior.
            for (x, y, width, height) in [
                (0, 0, cache.key.width, c.y),
                (
                    0,
                    c.y + c.height,
                    cache.key.width,
                    cache.key.height - c.y - c.height,
                ),
                (0, c.y, c.x, c.height),
                (
                    c.x + c.width,
                    c.y,
                    cache.key.width - c.x - c.width,
                    c.height,
                ),
            ] {
                painter.viewport(
                    Rect {
                        x,
                        y,
                        width,
                        height,
                    },
                    (0, 0),
                    |p| p.clear(),
                );
            }
            let source = retinue_render::painter::PixelSource::new(
                cache.image().bgra(),
                cache.key.width,
                cache.key.height,
            )
            .map_err(|e| e.to_string())?;
            for &region in repair.intersection(cache.content).rects() {
                painter.copy_source(&source, region, (region.x, region.y));
            }
        } else {
            painter.clear();
        }
        if let SurfaceScene::Ducats(_) = scene {
            super::ducats::draw_prepared(painter, &self.assets.ducats);
        }
        self.transient_paint
            .borrow_mut()
            .draw_prepared(painter, repair.bounds(), |_, _| {});
        Ok(())
    }

    pub(super) fn prepare_packet(
        &self,
        repair: &retinue_render::damage::Region,
        scene: SurfaceScene<'_>,
        wake: retinue_render::Wake,
    ) -> Result<retinue_render::PacketJob, String> {
        let _pass = self.render_host.begin_pass(0);
        let mut packets = Vec::new();
        match scene {
            SurfaceScene::Relic(..) => {
                let frame = self.frame().ok_or("no prepared relic frame")?;
                if let Some(image) = frame.image.get() {
                    packets.push(retinue_render::PacketJob::ready(
                        retinue_render::DrawPacket::image(image.clone(), (0, 0), frame.content),
                    ));
                } else {
                    let size = (frame.key.width, frame.key.height);
                    let full = Rect {
                        width: size.0,
                        height: size.1,
                        ..Rect::default()
                    };
                    packets.push(
                        self.static_paint
                            .prepare_packet(&full.into(), wake.clone())?
                            .rasterize(
                                size,
                                frame.image.clone(),
                                frame.content,
                                &self.render_host,
                                self.render_budget,
                                wake.clone(),
                            ),
                    );
                }
            }
            SurfaceScene::Ducats(_) => {
                packets.push(super::ducats::prepare_packet(
                    &self.assets.ducats,
                    repair,
                    wake.clone(),
                )?);
            }
            SurfaceScene::Empty => {}
        }
        packets.push(self.transient_paint.borrow().prepare_packet(repair, wake)?);
        Ok(retinue_render::PacketJob::stack(packets))
    }

    fn prepare_transients(
        &self,
        size: (u32, u32),
        animation: Option<(Duration, bool)>,
        status: Option<screens::StatusParams<'_>>,
    ) -> Result<(), String> {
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
        self.transient_paint
            .borrow_mut()
            .update(recording.finish(), size)?;
        Ok(())
    }

    #[cfg(test)]
    fn draw_transients(
        &self,
        painter: &mut Painter<'_>,
        animation: Option<Duration>,
        status: Option<screens::StatusParams<'_>>,
    ) {
        self.prepare_transients(
            (painter.width(), painter.height()),
            animation.map(|t| (t, false)),
            status,
        )
        .unwrap();
        self.transient_paint
            .borrow_mut()
            .prepare_rasters(&painter.visible_regions());
        self.transient_paint.borrow_mut().draw_prepared(
            painter,
            painter.visible_bounds(),
            |_, _| {},
        );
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
    let mut pixels = vec![0; (width * height * 4) as usize];
    let renderer = Renderer::load().map_err(|e| e.to_string())?;
    renderer.paint_surface(
        &mut pixels,
        dimensions,
        Rect {
            x: 0,
            y: 0,
            width,
            height,
        },
        SurfaceScene::Ducats(scene),
        None,
    )?;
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
    renderer.prepare_frame(FrameKey {
        width,
        height,
        scale: 1,
        scene: Scene::Relic {
            content: scene.clone(),
            view,
        },
    })?;
    let mut overlay = vec![0; renderer.frame().unwrap().image().byte_len()];
    renderer.paint_surface(
        &mut overlay,
        dimensions,
        Rect {
            x: 0,
            y: 0,
            width,
            height,
        },
        SurfaceScene::Relic(elapsed, false),
        None,
    )?;
    straight_rgba(&overlay, width, height)
}

fn suggestion_preview_offset(item_count: usize, elapsed: Duration) -> usize {
    const STEPS: [usize; 4] = [0, 2, 4, 2];
    let step = (elapsed.as_secs() as usize) % STEPS.len();
    STEPS[step].min(super::overlay_model::max_suggestion_offset(item_count))
}

fn render_notification_preview(dimensions: (u32, u32)) -> Result<image::RgbaImage, String> {
    let mut surface = vec![0; (screens::STATUS_WIDTH * screens::STATUS_HEIGHT * 4) as usize];
    let renderer =
        Renderer::load().map_err(|error| format!("could not load overlay renderer: {error}"))?;
    renderer.paint_surface(
        &mut surface,
        (screens::STATUS_WIDTH, screens::STATUS_HEIGHT),
        Rect {
            x: 0,
            y: 0,
            width: screens::STATUS_WIDTH,
            height: screens::STATUS_HEIGHT,
        },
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
    composition: &mut PaintSurface,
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
    composition.update(recording.finish(), (key.width, key.height))?;
    let content = composition
        .frame()
        .instances()
        .iter()
        .map(|instance| instance.visible_bounds())
        .fold(Rect::default(), Rect::union)
        .intersection(Rect {
            width: key.width,
            height: key.height,
            ..Rect::default()
        });
    *cache = Some(Frame {
        image: Default::default(),
        key,
        output,
        content,
        #[cfg(test)]
        render_threads: 0,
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
    fn async_relic_and_tooltip_packets_match_direct_rendering() {
        use std::{sync::mpsc, time::Instant};
        for size in [(1280, 720), (1920, 1080)] {
            for relic in [false, true] {
                let mut renderer = Renderer::load().unwrap();
                let mut oracle = Renderer::load().unwrap();
                if relic {
                    let key = reading_key(size, 1);
                    renderer.prepare_frame_layout(key.clone()).unwrap();
                    assert!(renderer.frame().unwrap().image.get().is_none());
                    oracle.prepare_frame(key).unwrap();
                }
                let tooltip = super::super::ducats::fixture(size);
                let scene = if relic {
                    SurfaceScene::Relic(Duration::from_millis(350), false)
                } else {
                    SurfaceScene::Ducats(&tooltip)
                };
                renderer.prepare_surface(size, scene, None).unwrap();
                let repair = Damage::Full.regions(size);
                let (wake, wakes) = mpsc::channel();
                let mut job = renderer
                    .prepare_packet(
                        &repair,
                        scene,
                        Arc::new(move || {
                            let _ = wake.send(());
                        }),
                    )
                    .unwrap();
                let deadline = Instant::now() + Duration::from_secs(10);
                let packet = loop {
                    if let Some(packet) = job.poll() {
                        break packet.unwrap();
                    }
                    wakes
                        .recv_timeout(deadline.saturating_duration_since(Instant::now()))
                        .unwrap();
                };
                if relic {
                    assert!(renderer.frame().unwrap().image.get().is_some());
                }
                drop(renderer);
                let actual = std::thread::spawn(move || {
                    let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
                    let mut painter =
                        Painter::with_threads(&mut pixels, size.0, size.1, NonZeroU32::MIN)
                            .unwrap();
                    packet.draw(&mut painter);
                    painter.finish().unwrap();
                    pixels
                })
                .join()
                .unwrap();
                let mut expected = vec![0; actual.len()];
                oracle
                    .paint_surface(&mut expected, size, repair, scene, None)
                    .unwrap();
                let mismatch = actual
                    .iter()
                    .zip(&expected)
                    .position(|(a, b)| a.abs_diff(*b) > 1);
                assert_eq!(mismatch, None, "size {size:?}, relic {relic}");
            }
        }
    }

    #[test]
    fn frame_rect_copy_leaves_other_pixels_untouched() {
        let frame = Frame {
            key: reading_key((8, 6), 1),
            image: Arc::new(std::sync::OnceLock::from(Arc::new(
                retinue_render::painter::RasterImage::from_bgra(vec![7; 8 * 6 * 4], 8, 6).unwrap(),
            ))),
            output: ScreenOutput::default(),
            content: Damage::Full.bounds((8, 6)).unwrap(),
            render_threads: 1,
        };
        let mut target = vec![3; frame.image().byte_len()];
        frame.restore(
            &mut target,
            Rect {
                x: 2,
                y: 1,
                width: 3,
                height: 2,
            },
        );
        for y in 0..6 {
            for x in 0..8 {
                let value = if (2..5).contains(&x) && (1..3).contains(&y) {
                    7
                } else {
                    3
                };
                assert_eq!(pixel(&target, 8, x, y), [value; 4]);
            }
        }
        frame.restore(&mut target, Damage::Full.bounds((8, 6)).unwrap());
        assert_eq!(target, frame.image().bgra());
    }

    #[test]
    fn shared_surface_tooltip_motion_and_removal_match_full_paint() {
        let size = (1920, 1080);
        let renderer = Renderer::load().unwrap();
        let mut surface = retinue_render::surface::Buffered::default();
        let mut buffers = vec![vec![0; (size.0 * size.1 * 4) as usize]; 3];
        for _ in &buffers {
            surface.add_buffer();
        }
        let mut expected = vec![0; (size.0 * size.1 * 4) as usize];
        for step in 0..12 {
            let mut tooltip = super::super::ducats::fixture(size);
            for n in [0, 2] {
                tooltip.hover.panel[n] += step as f32 * 9.0;
                tooltip.hover.price_label[n] += step as f32 * 9.0;
            }
            if step >= 5 {
                tooltip.listed = false;
            }
            let scene = if step == 10 {
                SurfaceScene::Empty
            } else {
                SurfaceScene::Ducats(&tooltip)
            };
            let snapshot = renderer.prepare_surface(size, scene, None).unwrap();
            surface.invalidate(Damage::Full);
            let slot = step % 3;
            let pass = renderer.surface_frame();
            let (target, source) = if step == 0 {
                (&mut buffers[slot], None)
            } else {
                let from = (step - 1) % 3;
                let (target, source) = if slot < from {
                    let (left, right) = buffers.split_at_mut(from);
                    (&mut left[slot], &right[0])
                } else {
                    let (left, right) = buffers.split_at_mut(slot);
                    (&mut right[0], &left[from])
                };
                (target, Some((from, source.as_slice())))
            };
            let submission = surface
                .render_queued(
                    slot,
                    size,
                    Some(snapshot),
                    target,
                    source,
                    pass.threads(),
                    |painter, repair| {
                        renderer.prepare_rasters(repair, scene);
                        renderer.draw_surface(painter, repair, scene)
                    },
                )
                .unwrap()
                .unwrap();
            renderer
                .paint_surface(&mut expected, size, Damage::Full.regions(size), scene, None)
                .unwrap();
            assert!(
                buffers[slot]
                    .iter()
                    .zip(&expected)
                    .all(|(a, b)| a.abs_diff(*b) <= 1),
                "tooltip step {step}"
            );
            surface.submitted(submission);
        }
    }

    #[test]
    fn loading_repairs_match_full_paint_with_rotating_buffers_and_hud() {
        for (size, scale) in [((1920, 1080), 1), ((2560, 1440), 1), ((2560, 1440), 2)] {
            let mut renderer = Renderer::load().unwrap();
            let key = reading_key(size, scale);
            renderer.prepare_frame(key.clone()).unwrap();
            let pulse = renderer.frame().unwrap().output.animation_bounds.unwrap();
            let mut buffers = vec![vec![0x71; (size.0 * size.1 * 4) as usize]; 3];
            let mut repaint = RepaintTracker::default();
            for _ in &buffers {
                repaint.add_buffer();
            }
            let mut partial_repairs = 0;
            for step in 0..16 {
                let show_hud = (2..10).contains(&step);
                if step == 2 || step == 10 {
                    repaint.invalidate(Damage::Full);
                }
                if step == 6 {
                    renderer.install_scene_assets(crate::domain::media::SceneAssets::default());
                    assert!(renderer.prepare_frame(key.clone()).unwrap());
                    repaint.invalidate(Damage::Full);
                }
                repaint.invalidate(Damage::rect(pulse));
                let index = [0, 1, 0, 2, 1][step % 5];
                let plan = repaint.plan(index, size).unwrap();
                let elapsed = Duration::from_millis(step as u64 * 137);
                let before = buffers[index].clone();
                renderer
                    .paint_surface(
                        &mut buffers[index],
                        size,
                        &plan.repair,
                        SurfaceScene::Relic(elapsed, false),
                        show_hud.then(|| overlapping_status(scale, pulse)),
                    )
                    .unwrap();
                repaint.submitted(index, plan.ticket);

                let mut expected = renderer.frame().unwrap().image().bgra().to_vec();
                let mut painter = Painter::new(&mut expected, size.0, size.1).unwrap();
                renderer.draw_transients(
                    &mut painter,
                    Some(elapsed),
                    show_hud.then(|| overlapping_status(scale, pulse)),
                );
                painter.finish().unwrap();
                assert!(
                    buffers[index]
                        .iter()
                        .zip(&expected)
                        .all(|(a, b)| a.abs_diff(*b) <= 1),
                    "full/partial mismatch: size={size:?} scale={scale} step={step}"
                );
                if plan.repair == pulse.into() {
                    partial_repairs += 1;
                    for y in 0..size.1 {
                        for x in 0..size.0 {
                            if !pulse.contains(f64::from(x), f64::from(y)) {
                                assert_eq!(
                                    pixel(&buffers[index], size.0, x, y),
                                    pixel(&before, size.0, x, y),
                                );
                            }
                        }
                    }
                }
            }
            assert!(partial_repairs >= 3);
        }
    }

    #[test]
    fn surface_scene_transitions_erase_old_content() {
        let size = (1920, 1080);
        let full = Damage::Full.bounds(size).unwrap();
        let mut renderer = Renderer::load().unwrap();
        let mut key = reading_key(size, 1);
        let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
        let mut repaint = RepaintTracker::default();
        repaint.add_buffer();
        let ducats = crate::presentation::ducats::fixture(size);
        for step in 0..4 {
            let scene = match step {
                0 => SurfaceScene::Ducats(&ducats),
                1 | 2 => {
                    if step == 2 {
                        let Scene::Relic { content, .. } = &mut key.scene;
                        *content = mock_relic_scene();
                    }
                    assert!(renderer.prepare_frame(key.clone()).unwrap());
                    SurfaceScene::Relic(Duration::from_millis(750), false)
                }
                _ => SurfaceScene::Empty,
            };
            repaint.invalidate(Damage::Full);
            let plan = repaint.plan(0, size).unwrap();
            assert_eq!(plan.repair, full.into());
            renderer
                .paint_surface(&mut pixels, size, plan.repair, scene, None)
                .unwrap();
            repaint.submitted(0, plan.ticket);
            match step {
                0 => assert!(pixels.iter().any(|byte| *byte != 0)),
                2 => assert!(pixels == renderer.frame().unwrap().image().bgra()),
                3 => assert!(pixels.iter().all(|byte| *byte == 0)),
                _ => {}
            }
        }
    }

    #[test]
    fn surface_rejects_mismatched_frames_before_copying() {
        let mut renderer = Renderer::load().unwrap();
        let size = (1920, 1080);
        let full = Damage::Full.bounds(size).unwrap();
        let mut pixels = vec![0x71; (size.0 * size.1 * 4) as usize];
        assert!(
            renderer
                .paint_surface(
                    &mut pixels,
                    size,
                    full,
                    SurfaceScene::Relic(Duration::ZERO, false),
                    None
                )
                .is_err()
        );
        renderer.prepare_frame(reading_key((1280, 720), 1)).unwrap();
        assert!(
            renderer
                .paint_surface(
                    &mut pixels,
                    size,
                    full,
                    SurfaceScene::Relic(Duration::ZERO, false),
                    None
                )
                .is_err()
        );
        assert!(
            renderer
                .paint_surface(&mut pixels[..4], size, full, SurfaceScene::Empty, None)
                .is_err()
        );
        assert!(pixels.iter().all(|byte| *byte == 0x71));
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
    fn static_relic_frame_is_reused_until_scene_changes() {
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

        assert!(renderer.prepare_frame(key.clone()).unwrap());
        let cached = renderer.frame().unwrap().image.get().unwrap().clone();
        assert!(!renderer.prepare_frame(key.clone()).unwrap());
        assert!(Arc::ptr_eq(
            &cached,
            renderer.frame().unwrap().image.get().unwrap()
        ));
        assert!(renderer.frame().unwrap().output.animation_bounds.is_none());
        renderer.frame = None;
        assert!(renderer.prepare_frame(key).unwrap());
        assert!(!Arc::ptr_eq(
            &cached,
            renderer.frame().unwrap().image.get().unwrap()
        ));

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
        assert!(renderer.prepare_frame(reading).unwrap());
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
                .prepare_frame(FrameKey {
                    width: size.0,
                    height: size.1,
                    scale: 1,
                    scene: Scene::Relic {
                        content: content.clone(),
                        view,
                    },
                })
                .unwrap();
            let frame = renderer.frame().unwrap();
            assert!(frame.output.animation_bounds.is_none());
            let image = frame.image().clone();
            let full = Damage::Full.regions(size);
            let mut surface = vec![0; image.byte_len()];
            let close = frame.output.close_bounds();
            renderer
                .paint_surface(
                    &mut surface,
                    size,
                    full.clone(),
                    SurfaceScene::Relic(Duration::ZERO, false),
                    None,
                )
                .unwrap();
            let idle = surface.clone();
            for hovered in [true, false] {
                assert!(
                    !renderer
                        .prepare_relic_layout(size, 1, &content, view)
                        .unwrap()
                );
                let scene = SurfaceScene::Relic(Duration::from_secs(1), hovered);
                let repair: retinue_render::damage::Region =
                    close.map(Into::into).unwrap_or_default();
                renderer
                    .paint_surface(&mut surface, size, repair, scene, None)
                    .unwrap();
                let mut reference = vec![0; image.byte_len()];
                renderer
                    .paint_surface(&mut reference, size, full.clone(), scene, None)
                    .unwrap();
                assert!(surface == reference);
                assert_eq!(surface != idle, hovered && close.is_some());
                assert!(Arc::ptr_eq(&image, renderer.frame().unwrap().image()));
            }
        }
    }

    #[test]
    fn suggestion_frame_exposes_rendered_hit_regions() {
        let mut renderer = Renderer::load().unwrap();
        let content = crate::relic::suggestion_fixture().unwrap();
        renderer
            .prepare_frame(FrameKey {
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
                .prepare_frame(FrameKey {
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
        let mut canvas = vec![0; 600 * 180 * 4];
        let renderer = Renderer::load().unwrap();
        let mut painter = Painter::new(&mut canvas, 600, 180).unwrap();
        painter.clear();
        renderer.draw_transients(
            &mut painter,
            None,
            Some(screens::StatusParams {
                scale: 1,
                origin: (24, 24),
                daemon: "DEV | retinue-daemon connected",
                player: "Warframe running (pid 12345)",
                detail: "DBWIN on | dbg 8 | relic rewards",
            }),
        );
        painter.finish().unwrap();

        assert_eq!(pixel(&canvas, 600, 12, 12), [0, 0, 0, 0]);
        assert!(pixel(&canvas, 600, 40, 40)[3] > 0);
        assert_eq!(pixel(&canvas, 600, 580, 160), [0, 0, 0, 0]);
    }

    #[test]
    fn status_text_updates_without_recreating_renderer() {
        let renderer = Renderer::load().unwrap();
        let mut canvas = vec![0; 600 * 180 * 4];
        let paint = |canvas: &mut [u8], detail| {
            renderer
                .paint_surface(
                    canvas,
                    (600, 180),
                    Rect {
                        x: 0,
                        y: 0,
                        width: 600,
                        height: 180,
                    },
                    SurfaceScene::Empty,
                    Some(screens::StatusParams {
                        scale: 1,
                        origin: (24, 24),
                        daemon: "DEV | retinue-daemon connected",
                        player: "Warframe running (pid 12345)",
                        detail,
                    }),
                )
                .unwrap();
        };
        paint(&mut canvas, "DBWIN off | dbg 0 | relic none");
        let stopped = canvas.clone();
        paint(&mut canvas, "DBWIN on | dbg 4498 | relic suggestions");
        assert_ne!(canvas, stopped);
        paint(&mut canvas, "DBWIN off | dbg 0 | relic none");
        assert_eq!(canvas, stopped);
    }

    #[test]
    fn queued_thread_counts_match_relic_frames() {
        for (width, height) in [(1920, 1080), (2560, 1440)] {
            let mut reference = None;
            for threads in [1, 2, 3, 4, 6, 8] {
                let mut renderer = Renderer::load().unwrap();
                renderer.render_budget = NonZeroU32::new(threads).unwrap();
                renderer
                    .prepare_frame(FrameKey {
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
                let pixels = renderer.frame().unwrap().image().bgra();
                if let Some(reference) = &reference {
                    assert!(
                        pixels == reference,
                        "pixel mismatch: size {width}x{height}, threads {threads}"
                    );
                } else {
                    reference = Some(pixels.to_vec());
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
                        (renderer, [a, b])
                    },
                    |(renderer, states), index| {
                        std::hint::black_box(renderer.prepare_surface(
                            size,
                            SurfaceScene::Ducats(&states[index % 2]),
                            None,
                        ).unwrap());
                    },
                    |_| serde_json::json!({"scale_kind": "buffer scale; fixture fits output dimensions"}),
                ));
            }
        }
        crate::render_bench::report_with_scope(
            "wf-tooltip",
            cases,
            "Prepared kiosk state to retained surface snapshot. Excludes game reads, daemon, rasterization, buffer repair and presentation. Unchanged is a repeated preparation, not an idle frame.",
        );
    }

    #[test]
    #[ignore = "make bench-overlays"]
    fn overlay_benchmark() {
        let mut cases = Vec::new();
        for size in [(1920, 1080), (2560, 1440), (3840, 2160)] {
            if crate::render_bench::selected("loading-buffer-cycle") {
                cases.push(crate::render_bench::measure(
                    "loading-buffer-cycle",
                    size,
                    1.0,
                    || {
                        let mut renderer = Renderer::load().unwrap();
                        renderer.render_budget = crate::render_bench::render_threads();
                        let buffers = vec![vec![0; (size.0 * size.1 * 4) as usize]; 3];
                        let mut repaint = RepaintTracker::default();
                        for _ in &buffers {
                            repaint.add_buffer();
                        }
                        (renderer, buffers, repaint)
                    },
                    |(renderer, buffers, repaint), index| {
                        if renderer.prepare_frame(reading_key(size, 1)).unwrap() {
                            repaint.invalidate(Damage::Full);
                        }
                        repaint.invalidate(Damage::rect(
                            renderer.frame().unwrap().output.animation_bounds.unwrap(),
                        ));
                        let buffer_index = index % 3;
                        let plan = repaint.plan(buffer_index, size).unwrap();
                        renderer
                            .paint_surface(
                                &mut buffers[buffer_index],
                                size,
                                plan.repair,
                                SurfaceScene::Relic(
                                    Duration::from_millis(index as u64 * 33),
                                    false,
                                ),
                                None,
                            )
                            .unwrap();
                        repaint.submitted(buffer_index, plan.ticket);
                    },
                    |(renderer, buffers, _)| {
                        serde_json::json!({
                            "canvas_bytes": buffers.iter().map(Vec::len).sum::<usize>(),
                            "buffer_count": buffers.len(),
                            "static_frame_bytes": renderer.frame().unwrap().image().byte_len(),
                            "content_bounds": format!("{:?}", renderer.frame().unwrap().content),
                            "render_threads": renderer.frame().unwrap().render_threads,
                            "assets": "embedded UI; no daemon assets",
                            "scale_kind": "buffer scale; layout uses output dimensions"
                        })
                    },
                ));
            }
            let mut policies = [
                ("static-frame-copy", false),
                ("static-frame-copy-cpu", false),
                ("scene-change", true),
                ("suggestion-scroll", true),
            ];
            if std::env::var_os("RETINUE_BENCH_REVERSE").is_some() {
                policies.reverse();
            }
            for (name, changing) in policies {
                if !crate::render_bench::selected(name) {
                    continue;
                }
                cases.push(crate::render_bench::measure(
                    name,
                    size,
                    1.0,
                    || {
                        let mut renderer = Renderer::load().unwrap();
                        renderer.render_budget = crate::render_bench::render_threads();
                        (
                            renderer,
                            vec![0; (size.0 * size.1 * 4) as usize],
                            if name == "suggestion-scroll" {
                                crate::relic::suggestion_fixture().unwrap()
                            } else {
                                mock_relic_scene()
                            },
                        )
                    },
                    |(renderer, pixels, content), index| {
                        renderer
                            .prepare_frame(FrameKey {
                                width: size.0,
                                height: size.1,
                                scale: 1,
                                scene: Scene::Relic {
                                    content: content.clone(),
                                    view: RelicViewState {
                                        suggestion_offset: if name == "suggestion-scroll" {
                                            (index % 2) * 2
                                        } else if changing {
                                            index % 4
                                        } else {
                                            0
                                        },
                                        interaction_active: false,
                                    },
                                },
                            })
                            .unwrap();
                        if name == "static-frame-copy-cpu" {
                            let _pass = renderer.render_host.begin_frame(NonZeroU32::MIN);
                            renderer
                                .prepare_surface(size, SurfaceScene::Relic(Duration::ZERO, false), None)
                                .unwrap();
                            renderer
                                .frame()
                                .unwrap()
                                .restore(pixels, Damage::Full.bounds(size).unwrap());
                            let mut painter = Painter::new(pixels, size.0, size.1).unwrap();
                            renderer.transient_paint.borrow_mut().prepare_rasters(&painter.visible_regions());
                            renderer.transient_paint.borrow_mut().draw_prepared(
                                &mut painter,
                                Damage::Full.bounds(size).unwrap(),
                                |_, _| {},
                            );
                            painter.finish().unwrap();
                        } else {
                            renderer
                                .paint_surface(
                                    pixels,
                                    size,
                                    Damage::Full.bounds(size).unwrap(),
                                    SurfaceScene::Relic(Duration::ZERO, false),
                                    None,
                                )
                                .unwrap();
                        }
                    },
                    |(renderer, pixels, _)| {
                        serde_json::json!({
                            "canvas_bytes": pixels.len(),
                            "final_pixels": crate::render_bench::pixel_fingerprint(pixels),
                            "render_threads": if name == "static-frame-copy-cpu" { 1 } else { renderer.frame().unwrap().render_threads },
                            "static_frame_bytes": renderer.frame().unwrap().image().byte_len(),
                            "content_bounds": format!("{:?}", renderer.frame().unwrap().content),
                            "assets": "embedded UI and mock scene; no daemon assets",
                            "scale_kind": "buffer scale; layout uses output dimensions"
                        })
                    },
                ));
            }
        }
        crate::render_bench::report("warframe", cases);
    }

    fn pixel(canvas: &[u8], width: u32, x: u32, y: u32) -> [u8; 4] {
        let offset = ((y * width + x) * 4) as usize;
        canvas[offset..offset + 4].try_into().unwrap()
    }
}
