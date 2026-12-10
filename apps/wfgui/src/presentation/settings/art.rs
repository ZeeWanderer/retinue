//! The custom-painted parts of Settings. Text may be described for recording
//! or already prepared for native issue; neither changes the page's drawing.
use super::{Action, GROUP, MUTED, RED, TEXT, rgb};
use retinue_render::{Rect, painter::CachedFont};
use retinue_ui::drawing::text::wrap_text;
use std::borrow::Cow;

pub(super) type Ink = [u8; 4];
pub(super) fn px(scale: f32, n: f32) -> u32 {
    (scale * n).round().max(1.) as u32
}
fn rect(x: u32, y: u32, width: u32, height: u32) -> Rect {
    Rect {
        x,
        y,
        width,
        height,
    }
}

#[derive(Clone, Copy)]
pub(super) struct Caption {
    text: &'static str,
    pub size: f32,
    pub medium: bool,
    wrap: Option<u32>,
}
impl Caption {
    fn new(text: &'static str, size: f32, medium: bool) -> Self {
        Self {
            text,
            size,
            medium,
            wrap: None,
        }
    }
    pub fn resolve(self, font: &CachedFont) -> Cow<'static, str> {
        match self.wrap {
            None => Cow::Borrowed(self.text),
            Some(w) => Cow::Owned(wrap_text(font, self.text, self.size, w as f32).join("\n")),
        }
    }
}
pub(super) struct Captions<T> {
    title: T,
    refresh: T,
    clear: T,
    cancel: T,
}
impl<T> Captions<T> {
    pub fn prepare(scale: f32, mut load: impl FnMut(Caption) -> T) -> Self {
        Self {
            title: load(Caption::new("Settings", 24. * scale, true)),
            refresh: load(Caption::new(Action::Refresh.label(), 14. * scale, false)),
            clear: load(Caption::new(Action::Confirm.label(), 14. * scale, false)),
            cancel: load(Caption::new(Action::Cancel.label(), 14. * scale, false)),
        }
    }
    fn button(&self, action: Action) -> &T {
        match action {
            Action::Refresh => &self.refresh,
            Action::Cancel => &self.cancel,
            _ => &self.clear,
        }
    }
}
pub(super) struct Dialog<T> {
    title: T,
    body: T,
}
impl<T> Dialog<T> {
    pub fn prepare(
        action: Action,
        width: u32,
        scale: f32,
        mut load: impl FnMut(Caption) -> T,
    ) -> Self {
        let text = if action == Action::ClearSource {
            "Remove downloaded source assets? They will be fetched again when needed."
        } else {
            "Remove rendered images? They will be generated again when needed."
        };
        Self {
            title: load(Caption::new(action.label(), 18. * scale, true)),
            body: load(Caption {
                wrap: Some(width.saturating_sub(px(scale, 48.))),
                ..Caption::new(text, 14. * scale, false)
            }),
        }
    }
}
pub(super) enum Placement {
    Top(u32, u32),
    Center(Rect),
}
pub(super) trait Brush<T> {
    type Error;
    fn fill(&mut self, rect: Rect, radius: u32, ink: Ink);
    fn outline(&mut self, rect: Rect, radius: u32, stroke: u32, ink: Ink);
    fn caption(&mut self, text: &T, position: Placement, ink: Ink) -> Result<(), Self::Error>;
}
#[derive(Clone, Copy)]
pub(super) enum Panel {
    Group,
    Separator,
}
impl Panel {
    pub fn paint<T>(self, brush: &mut impl Brush<T>, r: Rect, scale: f32) {
        match self {
            Self::Group => brush.fill(r, px(scale, 8.), GROUP),
            Self::Separator => brush.fill(r, 0, rgb(0x313a58)),
        }
    }
}
#[derive(Clone, Copy, Default, PartialEq)]
pub(super) struct Interaction {
    pub hover: Option<Action>,
    pub pressed: Option<Action>,
    pub keyboard_focus: Option<Action>,
}
impl Interaction {
    pub(super) fn button_state(self, action: Action, enabled: bool) -> (bool, bool) {
        (
            enabled && (self.hover == Some(action) || self.pressed == Some(action)),
            enabled && self.keyboard_focus == Some(action),
        )
    }
}
pub(super) fn button<T, B: Brush<T>>(
    brush: &mut B,
    captions: &Captions<T>,
    scale: f32,
    state: Interaction,
    action: Action,
    r: Rect,
    enabled: bool,
) -> Result<(), B::Error> {
    let danger = action.destructive() && enabled;
    let (hot, focused) = state.button_state(action, enabled);
    brush.fill(r, px(scale, 6.), if danger { RED } else { rgb(0x424c6b) });
    brush.fill(
        r.inset(px(scale, 1.)),
        px(scale, 5.),
        if hot { rgb(0x323c58) } else { GROUP },
    );
    if focused {
        brush.outline(
            r,
            px(scale, 6.),
            px(scale, 2.),
            crate::presentation::style::FOCUS,
        );
    }
    brush.caption(
        captions.button(action),
        Placement::Center(r),
        if !enabled {
            rgb(0x60677c)
        } else if danger {
            RED
        } else {
            TEXT
        },
    )
}
pub(super) fn modal_width(size: u32, scale: f32) -> u32 {
    px(scale, 440.).min(size.saturating_sub(px(scale, 32.)))
}
pub(super) fn modal_bounds(size: (u32, u32), scale: f32) -> Rect {
    let width = modal_width(size.0, scale);
    let height = px(scale, 198.).min(size.1);
    rect((size.0 - width) / 2, (size.1 - height) / 2, width, height)
}
pub(super) fn modal_buttons(modal: Rect, scale: f32) -> [(Action, Rect); 2] {
    let (width, height) = (px(scale, 90.), px(scale, 34.));
    let x = (modal.x + modal.width).saturating_sub(px(scale, 24.) + width);
    let y = (modal.y + modal.height).saturating_sub(px(scale, 24.) + height);
    [
        (
            Action::Cancel,
            rect(x.saturating_sub(width + px(scale, 10.)), y, width, height),
        ),
        (Action::Confirm, rect(x, y, width, height)),
    ]
}
pub(super) struct ChromeLayout {
    pub size: (u32, u32),
    pub scale: f32,
    pub left: u32,
    pub viewport: Rect,
    pub offset: f32,
    pub maximum: f32,
}
impl ChromeLayout {
    pub fn thumb(&self) -> Option<Rect> {
        if self.maximum <= 0. {
            return None;
        }
        let vh = self.viewport.height;
        let h = (vh as f32 * vh as f32 / (vh as f32 + self.maximum)).max(px(self.scale, 24.) as f32)
            as u32;
        Some(rect(
            self.size.0.saturating_sub(px(self.scale, 10.)),
            self.viewport.y
                + (vh.saturating_sub(h) as f32 * self.offset / self.maximum).round() as u32,
            px(self.scale, 5.),
            h,
        ))
    }
    pub fn paint<T, B: Brush<T>>(
        &self,
        brush: &mut B,
        captions: &Captions<T>,
        dialog: Option<&Dialog<T>>,
        state: Interaction,
    ) -> Result<(), B::Error> {
        let s = self.scale;
        brush.caption(&captions.title, Placement::Top(self.left, px(s, 23.)), TEXT)?;
        if let Some(t) = self.thumb() {
            brush.fill(t, px(s, 3.), rgb(0x6a738a));
        }
        if let Some(d) = dialog {
            let r = modal_bounds(self.size, s);
            brush.fill(rect(0, 0, self.size.0, self.size.1), 0, [0, 0, 0, 170]);
            brush.fill(r, px(s, 8.), GROUP);
            brush.caption(
                &d.title,
                Placement::Top(r.x + px(s, 24.), r.y + px(s, 22.)),
                TEXT,
            )?;
            brush.caption(
                &d.body,
                Placement::Top(r.x + px(s, 24.), r.y + px(s, 60.)),
                MUTED,
            )?;
            for (a, b) in modal_buttons(r, s) {
                button(brush, captions, s, state, a, b, true)?;
            }
        }
        Ok(())
    }
}
