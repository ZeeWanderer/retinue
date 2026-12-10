use super::{CHROME, VIEWPORT, frame::root::*};
use retinue_render::{Bounds, Key};
use retinue_ui::{authoring::ui, layout::anchors::AnchorPoint};

#[derive(Clone, Copy, Default, PartialEq)]
pub(in crate::presentation::settings) struct Viewport {
    pub width: f32,
    pub height: f32,
    pub bounds: Bounds,
    pub offset: f32,
}

pub(in crate::presentation::settings) struct SettingsView {
    pub content: Key,
    pub viewport: Viewport,
}

impl Authored for SettingsView {
    fn lower(&self) -> impl Node + '_ {
        let v = self.viewport;
        ui! {
            ZStack() {
                place(ScrollViewport(compose(self.content)).position(0.0, v.offset), v.bounds).named(VIEWPORT)
                place(slot(CHROME), Bounds::new(0.0, 0.0, v.width, v.height))
            }.alignment(AnchorPoint::TOP_LEADING).frame(frame(v.width, v.height))
        }
    }
}
