//! CPU frame runtime shared by the desktop and in-game overlays.
//!
//! [`sections::Sections`] describes ordered local ink and mounted children.
//! [`surface::mapped::Mapped`] tracks what a host actually presented. Required
//! image producers and the destination are scheduled for the residual repair;
//! an optional raster never holds up a frame.
#[cfg(any(test, feature = "test-control"))]
pub mod control;
pub mod flow;
mod physical;
pub mod pointer;
pub mod sections;
pub mod source;
pub mod surface;
pub use retinue_frame_program::{frame_projection, lower_body, lower_with};
