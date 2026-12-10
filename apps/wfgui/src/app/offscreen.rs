use crate::presentation::shell::{BACKGROUND, Shell};
use retinue_frame::surface::offscreen::Offscreen;
use retinue_render::damage::Region;
use retinue_ui::lowering::programs::Programs;
use std::num::{NonZeroU32, NonZeroUsize};

pub(crate) struct ShellOutput {
    programs: Programs,
    size: (u32, u32),
}

impl ShellOutput {
    pub fn new(size: (u32, u32)) -> Self {
        Self {
            programs: Programs::default(),
            size,
        }
    }

    pub fn paint(
        &mut self,
        shell: &Shell,
        pixels: Vec<u8>,
        repair: Option<&Region>,
        threads: NonZeroU32,
    ) -> Result<Vec<u8>, String> {
        shell.prepare_paint();
        let program = self.programs.root(|db| shell.program(db))?;
        let target = Offscreen {
            size: self.size,
            background: BACKGROUND,
            products: shell.products.clone(),
        };
        let host = shell.render_host();
        let lanes = NonZeroUsize::new(host.task_threads(threads).get() as usize).unwrap();
        let pixels = target.draw(&program, pixels, repair, &host.executor(), lanes)?;
        if let Some(accepted) = shell.presentation_receipt() {
            accepted();
        }
        Ok(pixels)
    }
}

#[cfg(test)]
pub(crate) fn paint_borrowed(
    scene: &std::sync::Arc<retinue_frame::sections::Sections>,
    size: (u32, u32),
    painter: &mut retinue_render::painter::Painter<'_>,
) {
    use retinue_render::work::{Executor, Limits};
    static POOL: std::sync::OnceLock<Executor> = std::sync::OnceLock::new();
    let lanes = NonZeroUsize::MIN;
    let pool = POOL.get_or_init(|| {
        Executor::new(Limits {
            participants: lanes,
            tasks: 64,
        })
    });
    if let Some(ink) = scene
        .borrowed_target(
            size,
            &painter.visible_regions(),
            &Default::default(),
            pool,
            lanes,
        )
        .unwrap()
    {
        ink.composite(painter);
    }
}
