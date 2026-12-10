//! Layout-independent paint recordings, native Blend2D operations and the cooperative executor.
//! [`PaintFrame`] records placement; [`RenderHost`] provides execution capacity.
//! Frame graph compilation, products, repair planning and presentation live in `retinue-frame`.

pub mod damage;
#[cfg(feature = "frame-lab")]
pub mod frame_lab;
mod geometry;
mod identity;
pub mod ink;
pub mod painter;
pub mod resources;
pub mod text;
pub mod thumbnails;
pub mod work;

mod analysis;
mod command;
mod context;
mod coverage;
pub(crate) mod frame;
mod host;
mod paint;
mod program;
mod properties;

pub use analysis::{Analysis, Effects, ResourceRead};
pub use context::OptimizationContext;
pub use coverage::{CacheHint, CollectionContext, CollectionMotion, CollectionRow};
pub use frame::{
    FrameRevision, FrameSnapshot, GroupUpdate, PaintFrame, PaintGroup, PaintInstance,
    PaintPlacement, PaintUpdate, PlacementUpdate,
};
pub use geometry::{Bounds, Rect};
pub use host::{HostPolicy, RenderHost};
pub use identity::{Key, PaintKey};
pub use image;
pub use paint::{
    CachePolicy, Color, Command, ImageFit, ImageSource, Pixels as PaintExtent, TextAlignment,
};
pub use program::{PaintProgram, ProgramId, ProgramStore};
pub type Wake = std::sync::Arc<dyn Fn() + Send + Sync>;
mod opacity;
pub use opacity::OpacityGroup;
pub use properties::{
    Clip, ClipId, PropertyBinding, PropertyChange, PropertyDefinitions, PropertyRevision,
    PropertyStats, TransformId, Translation,
};

impl Bounds {
    /// Snap a position with half-pixel ties toward +infinity, so an integer
    /// translation gives the same result before and after crossing the origin.
    #[inline]
    pub fn pixel_position(value: f32, scale: f32) -> i32 {
        (f64::from(value * scale) + 0.5).floor() as i32
    }

    pub fn pixels(self, scale: f32) -> PaintExtent {
        PaintExtent {
            x: Self::pixel_position(self.x, scale),
            y: Self::pixel_position(self.y, scale),
            width: (self.width * scale).round().max(0.0) as u32,
            height: (self.height * scale).round().max(0.0) as u32,
        }
    }
}
