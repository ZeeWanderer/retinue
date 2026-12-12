use crate::transition::ScalarTransition;
use std::time::{Duration, Instant};

mod wheel;
use wheel::WheelMotion;

/// Relative motion with the input timestamp shared by routing and sampling.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ScrollInput {
    delta: f32,
    at: Instant,
    source: Source,
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Source {
    Pixels,
    Step,
    Wheel(Duration),
}

impl ScrollInput {
    pub fn timestamp(self) -> Instant {
        self.at
    }

    pub fn is_direct(self) -> bool {
        matches!(self.source, Source::Pixels)
    }

    /// Direct manipulation, e.g. a touchpad that supplies its own momentum.
    pub fn pixels(delta: f32, at: Instant) -> Self {
        Self {
            delta,
            at,
            source: Source::Pixels,
        }
    }

    /// A discrete keyboard or scrollbar track action.
    pub fn step(delta: f32, at: Instant) -> Self {
        Self {
            delta,
            at,
            source: Source::Step,
        }
    }

    /// Wheel travel in viewport pixels, including fractions of a detent.
    pub fn wheel(delta: f32, at: Instant, interval: Duration) -> Self {
        Self {
            delta,
            at,
            source: Source::Wheel(interval),
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Padding {
    pub top: u32,
    pub right: u32,
    pub bottom: u32,
    pub left: u32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Viewport {
    pub bounds: crate::Rect,
    pub padding: Padding,
}

impl Viewport {
    pub fn content_width(self) -> u32 {
        self.bounds
            .width
            .saturating_sub(self.padding.left.saturating_add(self.padding.right))
    }

    pub fn extent(self, content_height: u32) -> u32 {
        self.padding
            .top
            .saturating_add(content_height)
            .saturating_add(self.padding.bottom)
    }

    pub fn translation(self, offset: u32) -> (i32, i32) {
        (
            (self.bounds.x + self.padding.left) as i32,
            (self.bounds.y + self.padding.top) as i32 - offset as i32,
        )
    }

    pub fn visible_content(self, offset: u32) -> (u32, u32) {
        (
            offset.saturating_sub(self.padding.top),
            self.bounds
                .height
                .saturating_sub(self.padding.top.saturating_sub(offset)),
        )
    }
}

#[derive(Default)]
pub struct Scroll {
    position: Position,
    target: f32,
    maximum: f32,
}

enum Position {
    Step(ScalarTransition),
    Wheel(WheelMotion),
}

impl Default for Position {
    fn default() -> Self {
        Self::Step(ScalarTransition::default())
    }
}

impl Scroll {
    pub fn resize(&mut self, content: f32, viewport: f32, now: Instant) {
        self.maximum = (content - viewport).max(0.0);
        if self.target > self.maximum {
            self.to(self.maximum, false, now);
        }
    }

    pub fn offset(&self, now: Instant) -> f32 {
        match &self.position {
            Position::Step(step) => step.value(now),
            Position::Wheel(wheel) => wheel.sample(now).0,
        }
        .clamp(0.0, self.maximum)
    }
    pub fn maximum(&self) -> f32 {
        self.maximum
    }

    pub fn apply(&mut self, input: ScrollInput) {
        let ScrollInput { delta, at, source } = input;
        if !delta.is_finite() || delta == 0.0 {
            return;
        }
        match source {
            Source::Pixels => self.to(self.offset(at) + delta, false, at),
            Source::Step => self.to(self.target + delta, true, at),
            Source::Wheel(interval) => {
                let target = (self.target + delta).clamp(0.0, self.maximum);
                if target == self.target {
                    return;
                }
                let (position, velocity) = match &self.position {
                    Position::Wheel(wheel) => wheel.sample(at),
                    Position::Step(_) => (self.offset(at), 0.0),
                };
                self.target = target;
                self.position =
                    Position::Wheel(WheelMotion::new(position, velocity, target, at, interval));
            }
        }
    }

    pub fn to(&mut self, position: f32, smooth: bool, now: Instant) {
        if !position.is_finite() {
            return;
        }
        let target = position.clamp(0.0, self.maximum);
        if smooth && target == self.target {
            return;
        }
        let mut step = ScalarTransition::default();
        if smooth {
            step.set(self.offset(now), now, Duration::ZERO);
            step.set(target, now, Duration::from_millis(120));
        } else {
            step.set(target, now, Duration::ZERO);
        }
        self.target = target;
        self.position = Position::Step(step);
    }

    pub fn reveal(&mut self, top: f32, bottom: f32, viewport: f32, now: Instant) {
        if top < self.target {
            self.to(top, false, now);
        } else if bottom > self.target + viewport {
            self.to(bottom - viewport, false, now);
        }
    }

    pub fn deadline(&self, now: Instant) -> Option<Instant> {
        match &self.position {
            Position::Step(step) => step.deadline(now, Duration::from_millis(16)),
            Position::Wheel(wheel) => wheel.deadline(now),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn list(start: Instant) -> Scroll {
        let mut scroll = Scroll::default();
        scroll.resize(10_400., 400., start);
        scroll
    }

    #[test]
    fn repeated_turns_maintain_speed_and_conserve_travel() {
        let start = Instant::now();
        let interval = Duration::from_millis(16);
        for (period, pixels) in [(96, 60.), (128, 60.), (12, 7.5)] {
            let mut scroll = list(start);
            let mut previous = 0.;
            let mut total = 0.;
            for ms in 0..1920 {
                let now = start + Duration::from_millis(ms);
                if ms % period == 0 {
                    scroll.apply(ScrollInput::wheel(pixels, now, interval));
                    total += pixels;
                }
                if ms % 16 == 0 {
                    let y = scroll.offset(now).round();
                    if ms >= 480 {
                        let mean = pixels * 16. / period as f32;
                        let step = y - previous;
                        assert!((step - mean).abs() <= mean * 0.35, "{period} ms: {step} px");
                    }
                    previous = y;
                }
            }
            let end = start + Duration::from_millis(2200);
            assert_eq!(scroll.offset(end), total);
            assert_eq!(scroll.deadline(end), None);
        }
    }

    #[test]
    fn wheel_interruption_uses_the_presented_offset_and_stops_waking() {
        let start = Instant::now();
        let mut scroll = list(start);
        let interval = Duration::from_millis(6);
        scroll.apply(ScrollInput::wheel(60., start, interval));
        assert_eq!(scroll.deadline(start), Some(start + interval));
        let at = start + Duration::from_millis(96);
        let before = scroll.offset(at);
        scroll.apply(ScrollInput::wheel(-60., at, interval));
        assert_eq!(scroll.offset(at), before);
        let after = at + Duration::from_millis(32);
        let moving = scroll.offset(after);
        assert!(moving < before);
        scroll.apply(ScrollInput::pixels(3.25, after));
        assert_eq!(scroll.offset(after), moving + 3.25);
        assert_eq!(scroll.deadline(after), None);
        scroll.apply(ScrollInput::wheel(60., after, interval));
        scroll.to(17., false, after);
        assert_eq!(scroll.deadline(after), None);
        assert_eq!(scroll.offset(after + Duration::from_secs(1)), 17.);
    }

    #[test]
    fn clamped_wheel_does_not_extend_motion_and_resize_cancels_it() {
        let start = Instant::now();
        let mut scroll = list(start);
        let interval = Duration::from_millis(8);
        scroll.apply(ScrollInput::wheel(-60., start, interval));
        assert_eq!(scroll.deadline(start), None);
        scroll.apply(ScrollInput::wheel(11_000., start, interval));
        let end = start + Duration::from_millis(100);
        let tick = end - Duration::from_millis(2);
        scroll.apply(ScrollInput::wheel(15., tick, interval));
        assert_eq!(scroll.deadline(tick), Some(end));
        assert_eq!(scroll.offset(end), 10_000.);
        scroll.apply(ScrollInput::wheel(-60., end, interval));
        scroll.resize(500., 400., end);
        assert_eq!(scroll.offset(end), 100.);
        assert_eq!(scroll.deadline(end), None);
    }

    #[test]
    fn padding_scrolls_with_content_instead_of_insetting_the_clip() {
        let viewport = Viewport {
            bounds: crate::Rect {
                x: 10,
                y: 20,
                width: 100,
                height: 80,
            },
            padding: Padding {
                top: 12,
                right: 7,
                bottom: 16,
                left: 5,
            },
        };
        assert_eq!(viewport.content_width(), 88);
        assert_eq!(viewport.extent(200), 228);
        assert_eq!(viewport.translation(0), (15, 32));
        assert_eq!(viewport.visible_content(0), (0, 68));
        assert_eq!(viewport.translation(50), (15, -18));
        assert_eq!(viewport.visible_content(50), (38, 80));
        let now = Instant::now();
        let mut scroll = Scroll::default();
        scroll.resize(
            viewport.extent(200) as f32,
            viewport.bounds.height as f32,
            now,
        );
        scroll.to(f32::MAX, false, now);
        assert_eq!(scroll.maximum(), 148.0);
        let (_, y) = viewport.translation(scroll.offset(now) as u32);
        assert_eq!(y + 200 + viewport.padding.bottom as i32, 100);

        let tiny = Viewport {
            bounds: crate::Rect {
                width: 3,
                height: 4,
                ..Default::default()
            },
            ..viewport
        };
        assert_eq!(tiny.content_width(), 0);
        assert_eq!(tiny.visible_content(0), (0, 0));
        assert_eq!(tiny.extent(0), 28);
    }

    #[test]
    fn scroll_clamps_reveals_and_stops_waking_when_settled() {
        let now = Instant::now();
        let mut scroll = Scroll::default();
        scroll.resize(1200.0, 400.0, now);
        scroll.apply(ScrollInput::step(300.0, now));
        assert_eq!(scroll.offset(now), 0.0);
        assert!(scroll.offset(now + Duration::from_millis(60)) > 200.0);
        let settled = now + Duration::from_secs(1);
        assert_eq!(scroll.offset(settled), 300.0);
        assert_eq!(scroll.deadline(settled), None);
        scroll.reveal(900.0, 1000.0, 400.0, settled);
        assert_eq!(scroll.offset(settled), 600.0);
        scroll.resize(500.0, 400.0, settled);
        assert_eq!(scroll.offset(settled), 100.0);
        scroll.to(f32::NAN, false, settled);
        assert_eq!(scroll.offset(settled), 100.0);
    }
}
