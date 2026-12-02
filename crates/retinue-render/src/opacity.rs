use crate::{
    PaintProgram, PaintStats,
    painter::{Painter, RasterImage},
};
use std::sync::{Arc, Mutex, OnceLock};

/// Retained during a transition, not an entry in the opportunistic raster cache.
pub struct OpacityGroup {
    pub(crate) program: PaintProgram,
    image: OnceLock<RasterImage>,
    prepare: Mutex<()>,
}

impl OpacityGroup {
    pub fn new(program: PaintProgram) -> Result<Arc<Self>, &'static str> {
        if program.analysis().effects.barrier {
            return Err("cannot isolate external ink");
        }
        let b = program.bounds();
        if b.x == i32::MIN || b.y == i32::MIN {
            return Err("group origin exceeds local paint coordinates");
        }
        Ok(Arc::new(Self {
            program,
            image: Default::default(),
            prepare: Mutex::new(()),
        }))
    }

    pub(crate) fn paint(
        &self,
        painter: &mut Painter<'_>,
        origin: (i32, i32),
        scale: f32,
        alpha: u8,
        stats: &mut PaintStats,
    ) {
        if alpha == 0 {
            return;
        }
        let b = self.program.bounds();
        if b.width == 0 || b.height == 0 {
            return;
        }
        if self.image.get().is_none() {
            let _guard = self.prepare.lock().unwrap_or_else(|err| err.into_inner());
            if self.image.get().is_none() {
                let fonts = painter.text_fonts().cloned();
                let made = RasterImage::render(b.width, b.height, |p| {
                    let mut draw = |p: &mut Painter<'_>| {
                        self.program.replay(
                            p,
                            (-b.x, -b.y),
                            &mut |_, _| unreachable!("validated local ink"),
                            true,
                            false,
                            stats,
                            &mut |_, _| None,
                        )
                    };
                    if let Some(fonts) = fonts {
                        p.with_text_fonts(&fonts, draw);
                    } else {
                        (draw)(p);
                    }
                });
                match made {
                    Ok(image) => {
                        let _ = self.image.set(image);
                    }
                    Err(error) => {
                        painter.fail(error);
                        return;
                    }
                }
            }
        }
        let factor = scale / self.program.scale();
        painter.translated(
            (
                origin
                    .0
                    .saturating_add((b.x as f32 * factor).round() as i32),
                origin
                    .1
                    .saturating_add((b.y as f32 * factor).round() as i32),
            ),
            |p| {
                p.draw_image_alpha(
                    self.image.get().unwrap(),
                    0,
                    0,
                    (b.width as f32 * factor).round() as u32,
                    (b.height as f32 * factor).round() as u32,
                    alpha,
                )
            },
        );
        stats.blits += 1;
    }
}
