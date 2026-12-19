use retinue_ui::window_input::{HeldShortcut, HoldSample};
use std::{
    f32::consts::{FRAC_PI_2, TAU},
    time::{Duration, Instant},
};

pub struct Sector<A> {
    pub title: String,
    pub mark: String,
    pub action: A,
}

pub struct Wheel<A> {
    pub slots: Vec<Sector<A>>,
    pub selected: Option<usize>,
    pub origin: (f32, f32),
    pub shortcut: Option<HeldShortcut>,
    pub next: Instant,
}

pub enum Outcome<A> {
    Changed(bool),
    Release(Option<A>),
}

impl<A: Copy> Wheel<A> {
    pub fn new(slots: Vec<Sector<A>>, shortcut: Option<HeldShortcut>) -> Self {
        Self {
            slots,
            selected: None,
            origin: shortcut.as_ref().map_or((0.5, 0.5), |hold| hold.origin),
            shortcut,
            next: Instant::now(),
        }
    }
    pub fn sectors(&self) -> usize {
        self.slots.len().max(6)
    }
    pub fn angle(&self, i: usize) -> f32 {
        TAU * i as f32 / self.sectors() as f32 - FRAC_PI_2
    }
    pub fn sample(&mut self, sample: HoldSample, zoom: f32) -> Outcome<A> {
        self.next = Instant::now() + Duration::from_millis(16);
        let (x, y) = sample.displacement;
        let index = if x.hypot(y) < 20. * zoom {
            None
        } else {
            let sector = ((y.atan2(x) + FRAC_PI_2) / TAU * self.sectors() as f32).round() as i32;
            let index = sector.rem_euclid(self.sectors() as i32) as usize;
            self.slots.get(index).map(|_| index)
        };
        if sample.down {
            Outcome::Changed(std::mem::replace(&mut self.selected, index) != index)
        } else {
            Outcome::Release(index.map(|i| self.slots[i].action))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn release_tracks_final_direction_and_cancels_at_center_or_empty_sector() {
        for count in [1, 3, 6, 12] {
            let mut wheel = Wheel::new(
                (0..count)
                    .map(|action| Sector {
                        title: String::new(),
                        mark: String::new(),
                        action,
                    })
                    .collect(),
                None,
            );
            for index in 0..wheel.sectors() {
                let (y, x) = wheel.angle(index).sin_cos();
                let Outcome::Release(selection) = wheel.sample(
                    HoldSample {
                        displacement: (x * 90., y * 90.),
                        down: false,
                    },
                    1.25,
                ) else {
                    panic!()
                };
                assert_eq!(selection, (index < count).then_some(index));
            }
            assert!(matches!(
                wheel.sample(
                    HoldSample {
                        displacement: (0., -100.),
                        down: true
                    },
                    1.
                ),
                Outcome::Changed(true)
            ));
            assert_eq!(wheel.selected, Some(0));
            assert!(matches!(
                wheel.sample(
                    HoldSample {
                        displacement: (0., -24.),
                        down: false
                    },
                    1.25
                ),
                Outcome::Release(None)
            ));
        }
    }
}
