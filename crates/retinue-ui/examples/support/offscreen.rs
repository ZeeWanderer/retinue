use retinue_frame::sections::{Sections, SurfaceProducts};
use retinue_render::{
    Color, PaintFrame,
    damage::Damage,
    work::{Executor, Limits},
};
use retinue_ui::lowering::programs::{Output, Programs};
use std::{num::NonZeroUsize, sync::Arc};

pub struct Offscreen {
    programs: Programs,
    products: SurfaceProducts,
    pool: Executor,
    lanes: NonZeroUsize,
}

impl Offscreen {
    pub fn new(lanes: NonZeroUsize) -> Self {
        Self {
            programs: Programs::default(),
            products: SurfaceProducts::default(),
            pool: Executor::new(Limits {
                participants: lanes,
                tasks: 16,
            }),
            lanes,
        }
    }

    pub fn resolve(&mut self, frame: &PaintFrame) -> Output {
        self.programs.root(|db| db.leaf(frame))
    }

    pub fn draw(
        &self,
        scene: &Arc<Sections>,
        pixels: Vec<u8>,
        size: (u32, u32),
        damage: Damage,
        background: Color,
    ) -> Result<Vec<u8>, String> {
        let repair = damage.regions(size);
        if repair.is_empty() {
            return Ok(pixels);
        }
        retinue_frame::surface::offscreen::Offscreen {
            size,
            background: background.bgra(),
            products: self.products.clone(),
        }
        .draw(scene, pixels, Some(&repair), &self.pool, self.lanes)
    }
}
