use super::{Body, Frame, ViewContext, ViewExt};
use crate::{
    layout::anchors::AnchorPoint,
    transition::{Animation, Interpolate},
};

/// Interpolated geometry of an open/closed container. Child lifetimes belong
/// to structural reconciliation, not to the disclosure.
#[derive(Clone, Copy)]
pub struct Disclosure(f32);

impl ViewContext<'_> {
    pub fn disclosure(&mut self, name: &'static str, expanded: bool) -> Disclosure {
        Disclosure(self.animated(name, if expanded { 1.0 } else { 0.0 }))
    }
    pub fn disclosure_with(
        &mut self,
        name: &'static str,
        expanded: bool,
        animation: Animation,
    ) -> Disclosure {
        Disclosure(self.animated_with(name, if expanded { 1.0 } else { 0.0 }, animation))
    }
}

impl Disclosure {
    pub fn between(self, collapsed: f32, expanded: f32) -> f32 {
        f32::interpolate(&collapsed, &expanded, self.0)
    }
    pub fn vertical(
        self,
        frame: Frame,
        collapsed: f32,
        expanded: f32,
        content: impl Body,
    ) -> impl Body {
        content
            .frame(
                frame
                    .height(self.between(collapsed, expanded))
                    .alignment(AnchorPoint::TOP_LEADING),
            )
            .clipped()
    }
}
