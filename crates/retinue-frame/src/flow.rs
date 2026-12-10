//! Width-proposed vertical flow. A child writes its local output once and
//! reports height; empty collections and absent branches do not consume gaps.
#[derive(Clone, Copy)]
pub struct Lane {
    pub x: f32,
    pub y: f32,
    pub width: f32,
}

pub struct Stack {
    origin: Lane,
    gap: f32,
    used: Option<f32>,
}
impl Stack {
    pub fn new(origin: Lane, gap: f32) -> Self {
        Self {
            origin,
            gap,
            used: None,
        }
    }
    pub fn child(&mut self, place: impl FnOnce(Lane) -> f32) {
        let offset = self.used.map_or(0., |h| h + self.gap);
        let height = place(Lane {
            y: self.origin.y + offset,
            ..self.origin
        });
        self.used = Some(offset + height);
    }
    pub fn height(&self) -> f32 {
        self.used.unwrap_or(0.)
    }
}
