use crate::domain::offers::window::{Visibility, Window};
use retinue_ui::Rect;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub(crate) enum Change {
    Visibility,
    Compact,
    Direction,
    Pin,
    Height(i8),
    Opacity(i8),
    Move([u16; 2]),
    ResetPosition,
}

impl Change {
    pub fn apply(self, window: &mut Window) {
        match self {
            Self::Visibility => {
                window.visibility = match window.visibility {
                    Visibility::WithOffers => Visibility::Always,
                    Visibility::Always => Visibility::Hidden,
                    Visibility::Hidden => Visibility::WithOffers,
                }
            }
            Self::Compact => window.compact = !window.compact,
            Self::Direction => window.bottom_up = !window.bottom_up,
            Self::Pin => window.pinned = !window.pinned,
            Self::Height(by) => {
                window.height = window.height.saturating_add_signed(by).clamp(30, 100)
            }
            Self::Opacity(by) => {
                window.opacity = window.opacity.saturating_add_signed(by).clamp(30, 100)
            }
            Self::Move(position) if !window.pinned => window.position = Some(position),
            Self::Move(_) => {}
            Self::ResetPosition => window.position = None,
        }
    }
}

#[derive(Clone, Copy)]
pub(crate) struct Placement {
    pub rect: Rect,
    size: (u32, u32),
    bottom_up: bool,
}

impl Placement {
    pub fn new(window: Window, size: (u32, u32), auto_x: u32, width: u32, height: u32) -> Self {
        let width = width.min(size.0);
        let height = height.min(size.1);
        let dx = size.0 - width;
        let dy = size.1 - height;
        // Keep the title fixed as the list grows, until it reaches the opposite edge.
        let (x, inset) = match window.position {
            None => (auto_x.min(dx), 0),
            Some([x, y]) => (offset(x, dx), offset(y, size.1).min(dy)),
        };
        let y = if window.bottom_up { dy - inset } else { inset };
        Self {
            rect: Rect {
                x,
                y,
                width,
                height,
            },
            size,
            bottom_up: window.bottom_up,
        }
    }

    pub fn grab(self, pointer: (f64, f64), gate: &retinue_client::reload::Gate) -> Option<Drag> {
        Some(Drag {
            start: self,
            pointer,
            pending: None,
            _hold: gate.try_interaction()?,
        })
    }
}

fn offset(value: u16, span: u32) -> u32 {
    (value as f64 * span as f64 / u16::MAX as f64).round() as u32
}

pub(crate) struct Drag {
    start: Placement,
    pointer: (f64, f64),
    pub pending: Option<[u16; 2]>,
    _hold: retinue_client::reload::Interaction,
}

impl Drag {
    pub fn update(&mut self, x: f64, y: f64) -> bool {
        let Placement {
            rect,
            size,
            bottom_up,
        } = self.start;
        let dx = size.0 - rect.width;
        let dy = size.1 - rect.height;
        let x = (rect.x as f64 + x - self.pointer.0)
            .round()
            .clamp(0., dx as f64) as u32;
        let y = (rect.y as f64 + y - self.pointer.1)
            .round()
            .clamp(0., dy as f64) as u32;
        let inset = if bottom_up { dy - y } else { y };
        let fraction =
            |n: u32, span: u32| (n as f64 * u16::MAX as f64 / span.max(1) as f64).round() as u16;
        let next = ((x, y) != (rect.x, rect.y)).then(|| [fraction(x, dx), fraction(inset, size.1)]);
        let changed = next != self.pending;
        self.pending = next;
        changed
    }
}
