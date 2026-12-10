//! Hand-lowered two-kernel template. The host supplies the viewport and its policy,
//! not the measured thumb or its destination.
use super::{Kernel, Port, Rect, Scene, Solid};

#[derive(Clone, Copy, PartialEq)]
pub struct Track {
    pub rail: Rect,
    pub hit: Rect,
    pub visible_units: u32,
    pub total_units: u32,
    pub minimum: u32,
    pub round_length: bool,
    pub minimum_travel: u32,
}

struct Measure;
impl Kernel for Measure {
    type Input = (u32, u32, u32, u32, bool, u32);
    type Output = u32;
    fn run((height, visible, total, minimum, round, travel): Self::Input) -> u32 {
        if total <= visible || visible == 0 || height <= travel {
            return 0;
        }
        let pixels = f64::from(height) * f64::from(visible) / f64::from(total);
        let length = if round {
            pixels.round()
        } else {
            pixels.floor()
        } as u32;
        length.max(minimum).min(height - travel)
    }
}

struct Place;
impl Kernel for Place {
    type Input = (Rect, u32, u32, u32);
    type Output = Rect;
    fn run((shape, travel, offset, limit): Self::Input) -> Rect {
        if shape.is_empty() {
            return Rect::default();
        }
        let shift = (f64::from(travel) * f64::from(offset) / f64::from(limit)).round();
        Rect {
            y: shape.y + shift as u32,
            ..shape
        }
    }
}

#[derive(Default)]
pub struct ScrollProgram {
    measure: Port<Measure>,
    place: Port<Place>,
}

impl ScrollProgram {
    pub fn resolve(
        &mut self,
        t: Track,
        offset: u32,
        base: Solid,
        thumb: Solid,
    ) -> (Scene<2>, [bool; 2]) {
        let (height, measured) = self.measure.read((
            t.rail.height,
            t.visible_units,
            t.total_units,
            t.minimum,
            t.round_length,
            t.minimum_travel,
        ));
        let shape = Rect { height, ..t.rail };
        let limit = t.total_units.saturating_sub(t.visible_units);
        let (rect, placed) = self.place.read((
            shape,
            t.rail.height - shape.height,
            offset.min(limit),
            limit,
        ));
        (
            Scene {
                ink: [base, Solid { rect, ..thumb }],
                hit: if rect.is_empty() {
                    Rect::default()
                } else {
                    t.hit
                },
            },
            [measured, placed],
        )
    }
}
