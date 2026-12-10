use super::{BACKGROUND, Damage, Shell};
use retinue_frame::surface::{mapped::ByAge, offscreen::Offscreen};
use retinue_ui::{lowering::programs::Programs, presentation_buffers::mapped::SurfaceInk};
use std::{
    num::{NonZeroU32, NonZeroUsize},
    time::{Duration, Instant},
};

/// Headless replay of the desktop host when the compositor supplies buffer age.
/// An idle frame doesn't rotate the target or advance its reported age.
pub(super) struct Backings {
    age: ByAge<SurfaceInk>,
    output: Offscreen,
    programs: Programs,
    pixels: [Vec<u8>; 3],
    presents: usize,
}
#[derive(Default)]
pub(super) struct Cost {
    pub resolve: Duration,
    pub plan: Duration,
    pub issue: Duration,
    pub repaired: u64,
    pub presented: u64,
}
impl Backings {
    pub fn new(size: (u32, u32)) -> Self {
        Self {
            age: Default::default(),
            output: Offscreen {
                size,
                background: BACKGROUND,
                products: Default::default(),
            },
            programs: Default::default(),
            pixels: std::array::from_fn(|_| vec![0; size.0 as usize * size.1 as usize * 4]),
            presents: 0,
        }
    }
    pub fn latest(&self) -> &[u8] {
        &self.pixels[(self.presents.checked_sub(1).expect("no presentation")) % self.pixels.len()]
    }
    pub fn issue(&mut self, shell: &Shell, damage: Damage, threads: NonZeroU32) -> Cost {
        let start = Instant::now();
        self.output.products = shell.products.clone();
        let program = self.programs.root(|db| shell.program(db)).unwrap();
        let resolved = Instant::now();
        let mut cost = Cost {
            resolve: resolved - start,
            ..Default::default()
        };
        self.age.invalidate(damage);
        let scene = SurfaceInk(program, BACKGROUND);
        let Some(bind) = self
            .age
            .resolve(self.output.size, scene, SurfaceInk::changes)
        else {
            cost.plan = resolved.elapsed();
            return cost;
        };
        let n = self.pixels.len();
        let plan = bind(if self.presents < n { 0 } else { n as u8 });
        cost.plan = resolved.elapsed();
        let start = Instant::now();
        let buf = &mut self.pixels[self.presents % n];
        let host = shell.render_host();
        let lanes = NonZeroUsize::new(host.task_threads(threads).get() as usize).unwrap();
        let done = plan
            .issue(|scene, repair, _| {
                cost.repaired = repair.area();
                *buf = self.output.draw(
                    &scene.0,
                    std::mem::take(buf),
                    Some(repair),
                    &host.executor(),
                    lanes,
                )?;
                Ok::<_, String>(())
            })
            .map_err(|(_, e)| e)
            .unwrap();
        self.age
            .present(done, |d| {
                cost.presented = d.regions(self.output.size).area();
                Ok::<_, ()>(())
            })
            .unwrap();
        if let Some(accept) = shell.presentation_receipt() {
            accept();
        }
        self.presents += 1;
        cost.issue = start.elapsed();
        cost
    }
}
