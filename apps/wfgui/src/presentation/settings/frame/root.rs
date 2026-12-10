//! Resolve the authored surface placement with a typed content token. A scroll
//! edit needs the content extent, not the view's strings, geometry or paint.
#![allow(non_snake_case)]
use super::super::{
    CHROME, CONTENT, VIEWPORT,
    settings_view::{SettingsView, Viewport},
};
use super::{Window, rect};
use retinue_render::{Bounds, Key, Rect};
use retinue_ui::layout::anchors::AnchorPoint;

pub(crate) trait Authored {
    fn lower(&self) -> impl Node + '_;
}
pub(crate) trait Node {
    fn finish(self) -> Plan;
}

#[derive(Clone, Copy, PartialEq)]
pub(crate) struct Layer {
    pub source: Key,
    name: Option<Key>,
    pub clip: Rect,
    pub origin: (i32, i32),
}
impl Layer {
    #[cfg(test)]
    pub fn local(self, x: u32, y: u32) -> Option<(f64, f64)> {
        self.clip.contains(x.into(), y.into()).then(|| {
            (
                f64::from(x) - f64::from(self.origin.0),
                f64::from(y) - f64::from(self.origin.1),
            )
        })
    }
    pub fn named(mut self, k: Key) -> Self {
        self.name = Some(k);
        self
    }
    pub fn visible(self, r: Rect) -> Rect {
        let x = i64::from(self.origin.0) + i64::from(r.x);
        let y = i64::from(self.origin.1) + i64::from(r.y);
        let left = x.max(i64::from(self.clip.x));
        let top = y.max(i64::from(self.clip.y));
        let right =
            (x + i64::from(r.width)).min(i64::from(self.clip.x) + i64::from(self.clip.width));
        let bottom =
            (y + i64::from(r.height)).min(i64::from(self.clip.y) + i64::from(self.clip.height));
        rect(
            left as u32,
            top as u32,
            (right - left).max(0) as u32,
            (bottom - top).max(0) as u32,
        )
    }
}
pub(crate) struct Source(Key, (f32, f32));
pub(crate) fn compose(k: Key) -> Key {
    k
}
pub(crate) fn ScrollViewport(k: Key) -> Source {
    Source(k, (0., 0.))
}
impl Source {
    pub(crate) fn position(mut self, x: f32, y: f32) -> Self {
        self.1 = (x, y);
        self
    }
}
pub(crate) fn slot(k: Key) -> Source {
    Source(k, (0., 0.))
}
pub(crate) fn place(src: Source, b: Bounds) -> Layer {
    Layer {
        source: src.0,
        name: None,
        clip: rect(
            b.x.round() as u32,
            b.y.round() as u32,
            b.width.round() as u32,
            b.height.round() as u32,
        ),
        origin: (
            (b.x - src.1.0).round() as i32,
            (b.y - src.1.1).round() as i32,
        ),
    }
}
pub(crate) fn frame(w: f32, h: f32) -> Rect {
    rect(0, 0, w.round() as u32, h.round() as u32)
}
pub(crate) struct Layers([Layer; 2]);
pub(crate) fn ZStack((a, b): (Layer, Layer)) -> Layers {
    Layers([a, b])
}
impl Layers {
    pub(crate) fn alignment(self, at: AnchorPoint) -> Self {
        assert_eq!(
            at,
            AnchorPoint::TOP_LEADING,
            "direct surface layout requires top-leading absolute placements"
        );
        self
    }
    pub(crate) fn frame(self, b: Rect) -> Plan {
        Plan(self.0.map(|mut l| {
            l.clip = l.clip.intersection(b);
            l
        }))
    }
}
#[derive(Clone, Copy, PartialEq)]
pub(crate) struct Plan(pub [Layer; 2]);
impl Node for Plan {
    fn finish(self) -> Plan {
        self
    }
}
impl Plan {
    pub fn viewport(self) -> Layer {
        self.0
            .into_iter()
            .find(|l| l.name == Some(VIEWPORT))
            .expect("missing scroll viewport")
    }
    pub fn chrome(self) -> Layer {
        self.0
            .into_iter()
            .find(|l| l.source == CHROME)
            .expect("missing chrome")
    }
}
pub(super) fn placement(win: &Window, offset: &u32, height: &u32) -> Plan {
    let vh = win.size.1.saturating_sub(win.header);
    SettingsView {
        content: CONTENT,
        viewport: Viewport {
            width: win.size.0 as f32,
            height: win.size.1 as f32,
            bounds: Bounds::new(
                win.left as f32,
                win.header as f32,
                win.width as f32,
                vh as f32,
            ),
            offset: (*offset).min(height.saturating_sub(vh)) as f32,
        },
    }
    .lower()
    .finish()
}
