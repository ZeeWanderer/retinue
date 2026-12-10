//! Draw a self-contained SDK recording on a caller-owned native target.
//! Windows and overlays use the same section compiler with their own executor and surface bank.
use super::programs::Programs;
use retinue_frame::sections::{SurfaceProducts, TargetInk};
use retinue_render::{
    Color, PaintFrame, Rect,
    damage::Region,
    painter::Painter,
    work::{Executor, Limits},
};
use std::{num::NonZeroUsize, sync::OnceLock};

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
        static SERIAL: OnceLock<Executor> = OnceLock::new();
        let lanes = NonZeroUsize::MIN;
        let pool = SERIAL.get_or_init(|| {
            Executor::new(Limits {
                participants: lanes,
                tasks: 1,
            })
        });
        self.programs.root(|db| db.leaf(frame))?.borrowed_target(
            frame.size(),
            repair,
            &self.products,
            pool,
            lanes,
        )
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
