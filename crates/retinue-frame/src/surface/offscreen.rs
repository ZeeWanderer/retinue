//! An owned CPU target for captures and offscreen replays. The caller keeps
//! its backing and product bank across frames; no presentation is implied.
use crate::sections::{Sections, SurfaceProducts};
use retinue_render::{
    damage::Region,
    painter::{Painter, PainterError},
    work::{Executor, Failure, Graph},
};
use std::{num::NonZeroUsize, sync::Arc};

pub struct Offscreen {
    pub size: (u32, u32),
    pub background: [u8; 4],
    pub products: SurfaceProducts,
}

impl Offscreen {
    pub fn draw(
        &self,
        scene: &Arc<Sections>,
        mut pixels: Vec<u8>,
        repair: Option<&Region>,
        pool: &Executor,
        lanes: NonZeroUsize,
    ) -> Result<Vec<u8>, String> {
        let (w, h) = self.size;
        let background = self.background;
        let mut graph = Graph::default();
        let mut output = scene.encode_surface(
            &mut graph,
            self.size,
            repair,
            &self.products,
            lanes,
            move |team, ink| {
                if let Some(ink) = ink {
                    let error = |e: PainterError| Failure::Failed(e.to_string().into());
                    let mut painter = Painter::hosted(&mut pixels, w, h, team).map_err(error)?;
                    ink.paint_on(&mut painter, background);
                    painter.finish().map_err(error)?;
                }
                Ok(pixels)
            },
        );
        pool.submit_frame(graph, || {})
            .map_err(|e| format!("offscreen admission: {e:?}"))?
            .wait()
            .map_err(|e| e.to_string())?;
        output
            .take()
            .ok_or("missing offscreen output")?
            .map_err(|e| format!("{e:?}"))
    }
}
