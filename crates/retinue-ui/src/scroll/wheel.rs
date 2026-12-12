use std::time::{Duration, Instant};

/// A wheel segment starts at the position and speed of its predecessor.
/// As in Chromium's ScrollOffsetAnimationCurve, the distance controls
/// duration, not how much travel a given notch adds.
pub(super) struct WheelMotion {
    at: Instant,
    duration: Duration,
    interval: Duration,
    from: f32,
    target: f32,
    y1: f32,
}

const X1: f32 = 0.42;
const X2: f32 = 1.0 - X1;

impl WheelMotion {
    pub fn new(from: f32, speed: f32, target: f32, at: Instant, interval: Duration) -> Self {
        let distance = target - from;
        // Short turns take 200 ms. A backlog of four 120 px steps takes 100 ms.
        let mut seconds = (0.2 - (f64::from(distance.abs()) - 120.0) / 3600.0).clamp(0.1, 0.2);
        let mut y1 = 0.0;
        if distance == 0.0 {
            seconds = 0.0;
        } else if speed * distance > 0.0 {
            // Initial dy/dx = y1 / X1. Shorten the segment to keep y1 <= 1,
            // preserving speed without overshooting a nearby edge.
            seconds = seconds.min(f64::from(distance / speed / X1));
            y1 = (X1 * seconds as f32 * speed / distance).min(1.0);
        }
        Self {
            at,
            duration: Duration::from_secs_f64(seconds),
            interval: interval.max(Duration::from_millis(1)),
            from,
            target,
            y1,
        }
    }

    pub fn sample(&self, now: Instant) -> (f32, f32) {
        let elapsed = now.saturating_duration_since(self.at);
        if elapsed >= self.duration {
            return (self.target, 0.0);
        }
        let seconds = self.duration.as_secs_f32();
        let progress = elapsed.as_secs_f32() / seconds;
        // These fixed x control points keep the derivative >= 0.87.
        let mut t = progress;
        for _ in 0..3 {
            t -= (cubic(t, X1, X2) - progress) / derivative(t, X1, X2);
        }
        let distance = self.target - self.from;
        let position = self.from + distance * cubic(t, self.y1, 1.0);
        let slope = derivative(t, self.y1, 1.0) / derivative(t, X1, X2);
        (position, slope * distance / seconds)
    }

    pub fn deadline(&self, now: Instant) -> Option<Instant> {
        let end = self.at + self.duration;
        (now < end).then(|| now + self.interval.min(end - now))
    }
}

fn cubic(t: f32, a: f32, b: f32) -> f32 {
    let u = 1.0 - t;
    t * (3.0 * u * (u * a + t * b) + t * t)
}

fn derivative(t: f32, a: f32, b: f32) -> f32 {
    let u = 1.0 - t;
    3.0 * (u * u * a + 2.0 * u * t * (b - a) + t * t * (1.0 - b))
}
