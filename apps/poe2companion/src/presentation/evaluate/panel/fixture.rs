use super::*;
use retinue_frame::sections::{SurfaceProducts, Target as Issued};
use retinue_render::{
    damage::Region,
    work::{Executor, Graph, Limits},
};
use std::num::NonZeroUsize;

/// A synchronous test surface. Input advances on acceptance just as it does on Wayland.
pub(super) struct PanelFixture {
    art: PanelArtwork,
    live: direct::Live,
    pool: Executor,
    lanes: NonZeroUsize,
    products: SurfaceProducts,
    size: (u32, u32),
}
impl std::ops::Deref for PanelFixture {
    type Target = PanelArtwork;
    fn deref(&self) -> &PanelArtwork {
        &self.art
    }
}
impl std::ops::DerefMut for PanelFixture {
    fn deref_mut(&mut self) -> &mut PanelArtwork {
        &mut self.art
    }
}
impl PanelFixture {
    pub fn new() -> Result<Self, String> {
        Self::with_lanes(NonZeroUsize::MIN)
    }
    pub fn with_lanes(lanes: NonZeroUsize) -> Result<Self, String> {
        Ok(Self {
            art: PanelArtwork::new()?,
            live: Default::default(),
            pool: Executor::new(Limits {
                participants: lanes,
                tasks: 1,
            }),
            lanes,
            products: Default::default(),
            size: (0, 0),
        })
    }
    pub fn layout(
        &self,
        size: (u32, u32),
        origin: (u32, u32),
        scale: f32,
        rows: &[Row],
        scroll: usize,
        two_titles: bool,
        model: &EvaluateModel,
    ) -> Layout {
        let next = self
            .art
            .describe(size, origin, scale, rows, scroll, two_titles, model);
        direct::Direct::default().layout(next, size, None, false)
    }
    pub fn present(
        &mut self,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
    ) -> Result<Damage, String> {
        self.present_at(frame, model, input, None)
    }
    pub fn present_at(
        &mut self,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        clock: Option<std::time::Instant>,
    ) -> Result<Damage, String> {
        self.live
            .prepare_scene_at(&mut self.art, frame, model, input, clock)?;
        let next = self.live.scene()?;
        let damage = self
            .live
            .accepted_sections()
            .map_or(Damage::Full, |old| old.changes(&next));
        self.live.presented(&mut self.art);
        self.size = frame.size;
        Ok(damage)
    }
    pub fn scene(&self) -> &std::sync::Arc<retinue_frame::sections::Sections> {
        self.live
            .accepted_sections()
            .expect("no accepted Evaluate frame")
    }
    pub fn deadline(&self) -> Option<std::time::Instant> {
        self.live.deadline(&self.art)
    }
    pub fn paint(
        &mut self,
        pixels: &mut Vec<u8>,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
    ) -> Result<(), String> {
        let repair = Rect {
            width: frame.size.0,
            height: frame.size.1,
            ..Default::default()
        };
        self.paint_region(pixels, frame, model, input, repair)
    }
    pub fn paint_region(
        &mut self,
        pixels: &mut Vec<u8>,
        frame: Frame,
        model: &EvaluateModel,
        input: &Interaction,
        repair: impl Into<Region>,
    ) -> Result<(), String> {
        self.live
            .prepare_scene_at(&mut self.art, frame, model, input, None)?;
        self.issue(&self.live.scene()?, pixels, frame.size, repair.into())?;
        self.live.presented(&mut self.art);
        self.size = frame.size;
        Ok(())
    }
    pub fn paint_presented(
        &self,
        pixels: &mut Vec<u8>,
        repair: impl Into<Region>,
    ) -> Result<(), String> {
        self.issue(self.scene(), pixels, self.size, repair.into())
    }
    fn issue(
        &self,
        scene: &std::sync::Arc<retinue_frame::sections::Sections>,
        pixels: &mut Vec<u8>,
        size: (u32, u32),
        repair: Region,
    ) -> Result<(), String> {
        let mut graph = Graph::default();
        *pixels = match scene.enqueue_surface(
            &mut graph,
            std::mem::take(pixels),
            size,
            Some(&repair),
            &self.products,
            self.lanes,
        ) {
            Issued::Unchanged(bytes) => bytes,
            Issued::Pending(mut out) => {
                self.pool
                    .submit_frame(graph, || {})
                    .map_err(|e| format!("{e:?}"))?
                    .wait()
                    .map_err(|e| e.to_string())?;
                out.take()
                    .ok_or("Evaluate target did not complete")?
                    .map_err(|e| format!("{e:?}"))?
            }
        };
        Ok(())
    }
}
