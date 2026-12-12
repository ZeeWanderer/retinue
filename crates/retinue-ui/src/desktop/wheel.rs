use crate::scroll::ScrollInput;
use std::time::{Duration, Instant};
use winit::{event::MouseScrollDelta, window::Window};

/// Convert a vertical Winit wheel frame once, before routing it to a scroll owner.
/// Pixel input already has its own pacing. Only detents need a display clock.
pub fn scroll_input(
    delta: MouseScrollDelta,
    pixels_per_notch: f32,
    at: Instant,
    window: &dyn Window,
) -> ScrollInput {
    normalize(delta, pixels_per_notch, at, || {
        Some(
            window
                .current_monitor()?
                .current_video_mode()?
                .refresh_rate_millihertz()?
                .get(),
        )
    })
}

fn normalize(
    delta: MouseScrollDelta,
    pixels_per_notch: f32,
    at: Instant,
    refresh: impl FnOnce() -> Option<u32>,
) -> ScrollInput {
    match delta {
        MouseScrollDelta::LineDelta(_, lines) => {
            let interval = refresh()
                .filter(|hz| *hz > 0)
                .map(|hz| Duration::from_nanos(1_000_000_000_000 / u64::from(hz)))
                .unwrap_or(Duration::from_millis(16));
            ScrollInput::wheel(-lines * pixels_per_notch, at, interval)
        }
        MouseScrollDelta::PixelDelta(position) => ScrollInput::pixels(-position.y as f32, at),
        _ => ScrollInput::pixels(0.0, at),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use winit::dpi::PhysicalPosition;

    #[test]
    fn fractional_steps_use_the_display_period_but_pixels_stay_direct() {
        let now = Instant::now();
        for scale in [1.0, 1.2, 2.0] {
            let step = 60.0 * scale;
            assert_eq!(
                normalize(MouseScrollDelta::LineDelta(0., -0.125), step, now, || Some(
                    164_800
                )),
                ScrollInput::wheel(7.5 * scale, now, Duration::from_nanos(6_067_961))
            );
            for unknown in [None, Some(0)] {
                assert_eq!(
                    normalize(MouseScrollDelta::LineDelta(0., 1.), step, now, || unknown),
                    ScrollInput::wheel(-step, now, Duration::from_millis(16))
                );
            }
            assert_eq!(
                normalize(
                    MouseScrollDelta::PixelDelta(PhysicalPosition::new(0., -7.25)),
                    step,
                    now,
                    || unreachable!()
                ),
                ScrollInput::pixels(7.25, now)
            );
        }
    }
}
