//! Native drawing commands and resource bindings consumed by frame sections.
pub mod canvas;
#[cfg(feature = "issue-census")]
pub mod census;
pub(crate) mod optional;
pub mod text;
