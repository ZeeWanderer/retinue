use crate::presentation_buffers::mapped::SurfaceInk;
use retinue_frame::surface::mapped::{ByAge, Mapped};
use retinue_render::damage::Damage;

// A mapped window names physical allocations. Only a window without allocation
// identity needs the compositor's buffer age to reconstruct its repair history.
pub(super) enum Output {
    Mapped(Mapped<SurfaceInk>),
    ByAge(ByAge<SurfaceInk>),
}
impl Output {
    pub fn new(mapped: bool) -> Self {
        if mapped {
            Self::Mapped(Default::default())
        } else {
            Self::ByAge(Default::default())
        }
    }
    pub fn invalidate(&mut self, damage: Damage) {
        match self {
            Self::Mapped(m) => m.invalidate(damage),
            Self::ByAge(a) => a.invalidate(damage),
        }
    }
    pub fn reset(&mut self) {
        match self {
            Self::Mapped(m) => m.reset(),
            Self::ByAge(a) => *a = Default::default(),
        }
    }
    pub fn is_dirty(&self) -> bool {
        match self {
            Self::Mapped(m) => m.is_dirty(),
            Self::ByAge(a) => a.is_dirty(),
        }
    }
}
