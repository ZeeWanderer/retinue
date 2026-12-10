//! Lower explicitly positioned, keyed content to local ink and hit records.
//! The recipe is consumed at preparation. Issued epochs retain neither a view
//! tree nor the application's (potentially single-threaded) canvas producers.
#![allow(non_snake_case)]
use crate::{
    drawing::{CanvasContent, Drawing},
    layout::{LayoutSize, anchors::Anchored},
};
use retinue_render::{
    Bounds, CachePolicy, Key, Rect,
    ink::{canvas::CanvasInk, text::FontBindings},
    painter::Painter,
};

pub trait Authored {
    fn lower(&self) -> impl Node + '_;
}
pub trait Node: Sized {
    fn append(self, out: &mut Vec<Item>);
    fn named(self, key: Key) -> Item {
        let mut list = children(self);
        assert_eq!(list.len(), 1, "a named view needs one layout root");
        list.pop().unwrap().named(key)
    }
}
fn children(n: impl Node) -> Vec<Item> {
    let mut out = vec![];
    n.append(&mut out);
    out
}
impl Node for Vec<Item> {
    fn append(self, out: &mut Vec<Item>) {
        out.extend(self);
    }
}
impl Node for Item {
    fn append(self, out: &mut Vec<Item>) {
        out.push(self);
    }
}
macro_rules! tuple {
    ($($n:ident),+) => {
        impl<$($n: Node),+> Node for ($($n,)+) {
            fn append(self,out:&mut Vec<Item>) { let ($($n,)+)=self; $($n.append(out);)+ }
        }
    };
}
tuple!(A);
tuple!(A, B);
tuple!(A, B, C);
tuple!(A, B, C, D);
tuple!(A, B, C, D, E);
tuple!(A, B, C, D, E, F);
tuple!(A, B, C, D, E, F, G);
tuple!(A, B, C, D, E, F, G, H);
impl<N: Node> Node for crate::authoring::Group<N> {
    fn append(self, out: &mut Vec<Item>) {
        self.0.append(out)
    }
}
pub fn compose(v: impl Authored) -> Vec<Item> {
    children(v.lower())
}
pub fn ForEach<I: IntoIterator, N: Node>(
    items: I,
    _key: impl Fn(&I::Item) -> Key,
    mut body: impl FnMut(I::Item) -> N,
) -> Vec<Item> {
    // No instance reconciliation inside an immutable prepared unit.
    let mut out = vec![];
    for i in items {
        body(i).append(&mut out);
    }
    out
}

enum Op {
    Empty,
    Canvas(Drawing),
    Positioned(Vec<Item>, Vec<(Key, Bounds)>),
    Anchored(Anchored, Vec<Item>),
}
pub struct Item {
    key: Option<Key>,
    size: Option<LayoutSize>,
    placement: Option<Bounds>,
    clip: bool,
    hit: bool,
    allows_hit: bool,
    op: Op,
}
impl Item {
    fn new(op: Op) -> Self {
        Self {
            key: None,
            size: None,
            placement: None,
            clip: false,
            hit: false,
            allows_hit: true,
            op,
        }
    }
    pub fn frame(mut self, size: LayoutSize) -> Self {
        self.size = Some(size);
        self
    }
    pub fn placed(mut self, bounds: Bounds) -> Self {
        self.placement = Some(bounds);
        self
    }
    pub fn named(mut self, k: Key) -> Self {
        self.key = Some(k);
        self
    }
    pub fn clipped(mut self) -> Self {
        self.clip = true;
        self
    }
    pub fn interactive(mut self) -> Self {
        self.hit = true;
        self
    }
    pub fn hit_testing(mut self, on: bool) -> Self {
        self.allows_hit = on;
        self
    }
    pub fn cache_policy(self, _: CachePolicy) -> Self {
        self
    } // The direct control always draws.
    pub fn child_frames(mut self, frames: impl IntoIterator<Item = (Key, Bounds)>) -> Self {
        let Op::Positioned(_, f) = &mut self.op else {
            panic!("child frames require positioned layout")
        };
        f.extend(frames);
        self
    }
    fn emit(
        self,
        b: Bounds,
        clip: Bounds,
        hit: bool,
        out: &mut Prepared,
        fonts: &mut FontBindings,
    ) {
        let clip = if self.clip {
            clip.intersection(b)
        } else {
            clip
        };
        let hit = hit && self.allows_hit;
        if hit && self.hit {
            out.hits.push((
                self.key.expect("interactive fixed leaf needs an ID"),
                b.intersection(clip),
            ));
        }
        match self.op {
            Op::Empty => (),
            Op::Canvas(art) => {
                let ops = art.record(Bounds::new(0., 0., b.width, b.height), Default::default());
                if !ops.is_empty() {
                    out.ink.push(Ink {
                        clip,
                        ops: CanvasInk::prepare_unit(&ops, out.scale, (b.x, b.y), fonts),
                    });
                }
            }
            Op::Positioned(items, frames) => {
                for item in items {
                    let local = item
                        .key
                        .and_then(|k| frames.iter().find(|(id, _)| *id == k).map(|(_, r)| *r))
                        .or(item.placement)
                        .unwrap_or(Bounds::new(0., 0., b.width, b.height));
                    item.emit(
                        Bounds::new(b.x + local.x, b.y + local.y, local.width, local.height),
                        clip,
                        hit,
                        out,
                        fonts,
                    );
                }
            }
            Op::Anchored(layout, items) => {
                let mut frames: Vec<_> = items
                    .iter()
                    .map(|i| {
                        let size = i
                            .size
                            .expect("fixed anchor children must declare both dimensions");
                        Bounds::new(0., 0., size.width, size.height)
                    })
                    .collect();
                layout
                    .place_measured(b, &mut frames, |k| {
                        items.iter().position(|i| i.key == Some(k))
                    })
                    .expect("valid measured anchors");
                for (i, r) in items.into_iter().zip(frames) {
                    i.emit(r, clip, hit, out, fonts);
                }
            }
        }
    }
}
pub fn empty() -> Item {
    Item::new(Op::Empty)
}
pub fn frame(w: f32, h: f32) -> LayoutSize {
    LayoutSize::new(w, h)
}
pub struct Canvas {}
impl Canvas {
    pub fn new(c: impl CanvasContent) -> Item {
        Canvas(c)
    }
}
pub fn Canvas(c: impl CanvasContent) -> Item {
    Item::new(Op::Canvas(Drawing::new(c)))
}
pub fn PositionedStack(size: LayoutSize, n: impl Node) -> Item {
    Item::new(Op::Positioned(children(n), vec![])).frame(size)
}
pub struct LayoutView {}
impl LayoutView {
    pub fn new(layout: Anchored, n: impl Node) -> Item {
        Item::new(Op::Anchored(layout, children(n)))
    }
}

struct Ink {
    clip: Bounds,
    ops: CanvasInk,
}
#[derive(Default)]
pub struct Prepared {
    scale: f32,
    extent: retinue_render::PaintExtent,
    ink: Vec<Ink>,
    hits: Vec<(Key, Bounds)>,
}
impl Prepared {
    pub fn new(v: &impl Authored, size: LayoutSize, scale: f32, fonts: &mut FontBindings) -> Self {
        let b = Bounds::new(0., 0., size.width, size.height);
        let mut out = Self {
            scale,
            extent: b.pixels(scale),
            ..Default::default()
        };
        for item in children(v.lower()) {
            item.emit(b, b, true, &mut out, fonts);
        }
        out
    }
    pub fn coverage(&self, origin: (i32, i32), clip: Rect) -> Rect {
        self.extent.visible(origin, clip)
    }
    /// Compare local paint products in painter order at the same placement.
    /// Hits belong to the issued epoch and do not dirty pixels.
    pub fn changed_ink(
        &self,
        next: &Self,
        origin: (i32, i32),
        clip: Rect,
        mut add: impl FnMut(Rect),
    ) {
        if self.scale != next.scale || self.ink.len() != next.ink.len() {
            add(self.coverage(origin, clip));
            add(next.coverage(origin, clip));
            return;
        }
        for (a, b) in self.ink.iter().zip(&next.ink) {
            let ac = a.clip.pixels(self.scale).visible(origin, clip);
            let bc = b.clip.pixels(next.scale).visible(origin, clip);
            if ac == bc {
                a.ops.changed_ink(&b.ops, origin, ac, &mut add);
            } else {
                add(a.ops.coverage(origin, ac));
                add(b.ops.coverage(origin, bc));
            }
        }
    }
    pub fn paint(&self, p: &mut Painter<'_>, origin: (i32, i32), scale: f32, clip: Rect) {
        for ink in &self.ink {
            let region = ink.clip.pixels(scale).visible(origin, clip);
            if region.is_empty() {
                continue;
            }
            p.viewport(region, (0, 0), |p| ink.ops.issue(p, origin));
        }
    }
    pub fn hit(
        &self,
        origin: (i32, i32),
        scale: f32,
        clip: Rect,
        point: (f64, f64),
    ) -> Option<Key> {
        if !clip.contains(point.0, point.1) {
            return None;
        }
        let (x, y) = (
            (point.0 - f64::from(origin.0)) / f64::from(scale),
            (point.1 - f64::from(origin.1)) / f64::from(scale),
        );
        self.hits
            .iter()
            .rev()
            .find(|(_, r)| r.contains(x, y))
            .map(|(k, _)| *k)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn subpixel_hit_edges_are_layout_not_raster_bounds() {
        let key = Key::new("fractional", 0);
        let page = Prepared {
            hits: vec![(key, Bounds::new(0.375, 2.5, 3.5, 1.75))],
            ..Default::default()
        };
        let clip = Rect {
            width: 20,
            height: 20,
            ..Default::default()
        };
        for scale in [1., 1.2, 2.] {
            let s = f64::from(scale);
            let hit = |x: f64| page.hit((4, 3), scale, clip, (4. + x * s, 3. + 3. * s));
            assert_eq!(hit(0.36), None);
            assert_eq!(hit(0.38), Some(key));
            assert_eq!(hit(3.87), Some(key));
            assert_eq!(hit(3.88), None);
        }
    }
}
