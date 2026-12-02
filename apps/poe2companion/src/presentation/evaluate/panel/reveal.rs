use retinue_ui::transition::{Animation, Easing, Tween};
use std::time::{Duration, Instant};

pub(super) fn pulse(elapsed: Duration) -> f32 {
    let t = elapsed
        .saturating_sub(Duration::from_millis(500))
        .as_secs_f32()
        % 2.0;
    (1.0 - (t * std::f32::consts::PI).cos()) * 0.5
}

#[derive(Default)]
pub(super) struct Reveal {
    height: Option<Tween<f32>>,
    size: (u32, u32),
    scale: f32,
    stage: (bool, bool, bool),
    pub next: Option<Instant>,
}

impl Reveal {
    pub fn has_item_on(&self, size: (u32, u32), scale: f32) -> bool {
        self.size == size && self.scale == scale && self.stage.0
    }

    pub fn sample(
        &mut self,
        target: u32,
        size: (u32, u32),
        scale: f32,
        stage: (bool, bool, bool),
        now: Instant,
    ) -> u32 {
        let target = target as f32;
        let height = self.height.get_or_insert_with(|| Tween::new(target));
        if self.size != size || self.scale != scale {
            height.snap(target);
        } else if target != *height.target() {
            if self.stage != stage && target > height.value(now) {
                height.set(
                    target,
                    now,
                    Animation::new(Duration::from_millis(180)).easing(Easing::OutCubic),
                );
            } else {
                height.snap(target);
            }
        }
        self.size = size;
        self.scale = scale;
        self.stage = stage;
        height.advance(now);
        self.next = height.deadline(now, Duration::from_millis(16));
        height.value(now).round() as u32
    }
}
