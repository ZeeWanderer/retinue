//! Independent geometry and render fixtures for comparisons in application tests.
use crate::{
    Rect,
    damage::Region,
    painter::{Painter, PainterError},
};
pub mod scroll;
pub trait Kernel {
    type Input: PartialEq + Copy;
    type Output: Copy;
    fn run(input: Self::Input) -> Self::Output;
}

pub struct Port<K: Kernel>(Option<(K::Input, K::Output)>);

impl<K: Kernel> Default for Port<K> {
    fn default() -> Self {
        Self(None)
    }
}

impl<K: Kernel> Port<K> {
    pub fn read(&mut self, input: K::Input) -> (K::Output, bool) {
        if let Some((old, value)) = self.0
            && old == input
        {
            return (value, false);
        }
        let value = K::run(input);
        self.0 = Some((input, value));
        (value, true)
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub struct Solid {
    pub rect: Rect,
    pub radius: u32,
    pub bgra: [u8; 4],
}

/// A small ordered output and its input geometry, published together.
#[derive(Clone, Copy)]
pub struct Scene<const N: usize> {
    pub ink: [Solid; N],
    pub hit: Rect,
}

/// An acquired backing store has its own history, independent of the newest scene.
/// Own the test surface so a caller cannot reuse a history with different pixels.
pub struct Target<const N: usize> {
    bounds: Rect,
    pixels: Vec<u8>,
    submitted: Option<[Solid; N]>,
}

impl<const N: usize> Target<N> {
    pub fn new(width: u32, height: u32) -> Self {
        Self {
            bounds: Rect {
                x: 0,
                y: 0,
                width,
                height,
            },
            pixels: vec![0; width as usize * height as usize * 4],
            submitted: None,
        }
    }

    pub fn pixels(&self) -> &[u8] {
        &self.pixels
    }

    /// Exact differential against the corresponding crop of an independent host render.
    pub fn check_crop(&self, frame: &[u8], stride_pixels: u32, origin: (u32, u32)) {
        let row_bytes = self.bounds.width as usize * 4;
        assert!(origin.0 + self.bounds.width <= stride_pixels);
        for y in 0..self.bounds.height as usize {
            let start = ((origin.1 as usize + y) * stride_pixels as usize + origin.0 as usize) * 4;
            let expected = &frame[start..start + row_bytes];
            let got = &self.pixels[y * row_bytes..(y + 1) * row_bytes];
            if let Some(i) = got.iter().zip(expected).position(|(a, b)| a != b) {
                let x = (i / 4) * 4;
                panic!(
                    "pixel ({}, {}) candidate {:?}, host {:?}",
                    origin.0 + (x / 4) as u32,
                    origin.1 + y as u32,
                    &got[x..x + 4],
                    &expected[x..x + 4]
                );
            }
        }
    }

    pub fn issue(&mut self, scene: Scene<N>) -> Result<Issued<'_, N>, PainterError> {
        let repair = match self.submitted {
            None => Region::from(self.bounds),
            Some(old) => Region::new(
                old.iter()
                    .zip(&scene.ink)
                    .filter(|(a, b)| a != b)
                    .flat_map(|(a, b)| [a.rect, b.rect])
                    .map(|r| r.intersection(self.bounds)),
            ),
        };
        if !repair.is_empty() {
            // A failed or abandoned issue may already have modified these pixels.
            self.submitted = None;
            let mut p = Painter::with_threads(
                &mut self.pixels,
                self.bounds.width,
                self.bounds.height,
                std::num::NonZeroU32::MIN,
            )?;
            for &clip in repair.rects() {
                p.viewport(clip, (0, 0), |p| {
                    p.clear();
                    for op in scene.ink {
                        if !op.rect.intersection(clip).is_empty() {
                            let r = op.rect;
                            p.fill_rounded_rect(r.x, r.y, r.width, r.height, op.radius, op.bgra);
                        }
                    }
                });
            }
            p.finish()?;
        }
        Ok(Issued {
            target: self,
            ink: scene.ink,
            repair,
        })
    }
}

#[must_use = "only a successful presentation advances target history"]
pub struct Issued<'a, const N: usize> {
    target: &'a mut Target<N>,
    ink: [Solid; N],
    pub repair: Region,
}

impl<const N: usize> Issued<'_, N> {
    pub fn submitted(self) {
        self.target.submitted = Some(self.ink);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hosted_painter_matches_direct_pixels_with_reserved_workers() {
        use crate::work::{Executor, Graph, Limits, Priority};
        use std::num::NonZeroUsize;
        fn draw(p: &mut Painter<'_>) {
            p.clear();
            for i in 0..90 {
                let rect = Rect {
                    x: i * 7 % 117,
                    y: i * 13 % 89,
                    width: 52,
                    height: 32,
                };
                p.fill_rounded_rect(
                    rect.x,
                    rect.y,
                    rect.width,
                    rect.height,
                    8,
                    [175, 25, 83, 130],
                );
                p.outline(rect, 5, 3, [90, 255, 130, 183]);
                p.draw_line(
                    (0.5, rect.y as f64),
                    (rect.x as f64, 127.25),
                    2.25,
                    [10, 200, 70, 210],
                );
            }
        }
        let mut reference = vec![0; 180 * 128 * 4];
        let mut p = Painter::new(&mut reference, 180, 128).unwrap();
        draw(&mut p);
        p.finish().unwrap();
        assert!(reference.iter().any(|&x| x != 0));
        for width in [1, 2, 4] {
            let lanes = NonZeroUsize::new(width).unwrap();
            let pool = Executor::new(Limits {
                participants: lanes,
                tasks: 8,
            });
            let mut graph = Graph::default();
            let mut output = graph.add_parallel_owned(&[], lanes, |_, workers| {
                let mut pixels = vec![17; 180 * 128 * 4];
                let mut painter = Painter::hosted(&mut pixels, 180, 128, workers).unwrap();
                draw(&mut painter);
                painter.finish().unwrap();
                Ok(pixels)
            });
            pool.submit(graph, Priority::Foreground, || {})
                .unwrap()
                .wait()
                .unwrap();
            let actual = output.take().unwrap().unwrap();
            assert_eq!(
                actual.iter().zip(&reference).position(|(a, b)| a != b),
                None,
                "width {width}"
            );
        }
    }

    #[test]
    fn rejected_issue_and_old_buffer_recover_without_damage_from_hit_only_changes() {
        let rect = Rect {
            x: 2,
            y: 1,
            width: 6,
            height: 5,
        };
        let scene = |x| Scene {
            ink: [Solid {
                rect: Rect { x, ..rect },
                radius: 2,
                bgra: [60, 80, 200, 145],
            }],
            hit: rect,
        };
        let mut target = Target::new(18, 9);
        let mut other = Target::new(18, 9);
        target.issue(scene(2)).unwrap().submitted();
        drop(target.issue(scene(5)).unwrap());
        let retry = target.issue(scene(9)).unwrap();
        assert_eq!(retry.repair.area(), 18 * 9);
        retry.submitted();
        other.issue(scene(9)).unwrap().submitted();
        assert_eq!(target.pixels(), other.pixels());
        other.issue(scene(3)).unwrap().submitted();
        other.issue(scene(9)).unwrap().submitted();
        assert_eq!(target.pixels(), other.pixels());
        let mut same = scene(9);
        same.hit = Rect::default();
        assert!(target.issue(same).unwrap().repair.is_empty());
    }
}
