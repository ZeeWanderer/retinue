//! Draw a self-contained SDK recording on a caller-owned native target.
//! Windows and overlays use the same section compiler with their own executor and surface bank.
use super::programs::Programs;
use retinue_frame::sections::{SurfaceProducts, TargetInk};
use retinue_render::{Color, PaintFrame, Rect, damage::Region, painter::Painter};

#[derive(Default)]
pub struct RecordedSurface {
    programs: Programs,
    pub products: SurfaceProducts,
}

impl RecordedSurface {
    pub fn bind(
        &mut self,
        frame: &PaintFrame,
        repair: &Region,
    ) -> Result<Option<TargetInk>, String> {
        self.programs
            .root(|db| db.leaf(frame))?
            .serial_target(frame.size(), repair, &self.products)
    }

    pub fn paint(
        &mut self,
        frame: &PaintFrame,
        p: &mut Painter<'_>,
        bounds: Rect,
        background: Color,
    ) {
        let area = p.visible_regions().intersection(bounds);
        if let Some(ink) = self.bind(frame, &area).expect("self-contained recording") {
            ink.paint_on(p, background.bgra());
        }
    }
}
