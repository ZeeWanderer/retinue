//! Finite, intrinsic-size layout. Fold sizes bottom-up while building local
//! children. Only named boxes and structural replacement slots need publication.
#![allow(non_snake_case)]
use crate::{
    authoring::{Conditional, Group, HorizontalAlignment, VerticalAlignment},
    layout::{Insets, anchors::AnchorPoint},
};
use retinue_render::{Bounds, Key};

pub struct Element {
    size: [f32; 2],
    at: [f32; 2],
    name: Option<Key>,
    children: Vec<Element>,
    stack: Option<(usize, f32)>,
    route: u64,
    branches: Vec<u64>,
}
pub fn empty() -> Element {
    Element::new([0.; 2], vec![])
}
impl Element {
    fn new(size: [f32; 2], children: Vec<Element>) -> Self {
        Self {
            size,
            at: [0.; 2],
            name: None,
            children,
            stack: None,
            route: 1,
            branches: Vec::new(),
        }
    }
    pub fn named(mut self, key: Key) -> Self {
        self.name = Some(key);
        self
    }
    pub fn offset(mut self, x: f32, y: f32) -> Self {
        self.at[0] += x;
        self.at[1] += y;
        self
    }
    pub fn frame(self, frame: Frame) -> Self {
        let [w, h] = self.size;
        let size = [frame.w.unwrap_or(w), frame.h.unwrap_or(h)];
        Self::new(
            size,
            vec![self.offset(
                (size[0] - w) * frame.anchor.x,
                (size[1] - h) * frame.anchor.y,
            )],
        )
    }
    pub fn padding(self, insets: impl Into<Insets>) -> Self {
        let i = insets.into();
        let size = [
            self.size[0] + i.left + i.right,
            self.size[1] + i.top + i.bottom,
        ];
        Self::new(size, vec![self.offset(i.left, i.top)])
    }
    pub fn alignment(mut self, align: impl CrossAlignment) -> Self {
        let (axis, k) = align.value();
        let (major, old) = self.stack.expect("alignment requires a stack");
        assert_eq!(major, 1 - axis, "alignment must be on the cross axis");
        for c in &mut self.children {
            c.at[axis] += (k - old) * (self.size[axis] - c.size[axis]);
        }
        self.stack = Some((major, k));
        self
    }

    pub fn visit(&self, emit: &mut impl FnMut(Key, Option<Key>, Bounds)) {
        self.place([0.; 2], None, 1, emit)
    }
    fn place(
        &self,
        origin: [f32; 2],
        parent: Option<Key>,
        path: u64,
        emit: &mut impl FnMut(Key, Option<Key>, Bounds),
    ) {
        let at = [origin[0] + self.at[0], origin[1] + self.at[1]];
        let name = self.name;
        if let Some(k) = name {
            emit(
                k,
                parent,
                Bounds::new(at[0], at[1], self.size[0], self.size[1]),
            );
        }
        place_children(&self.children, 0, at, name.or(parent), path, emit);
    }
}
fn next(p: u64, child: u64) -> u64 {
    (p ^ child).wrapping_mul(0x100000001b3)
}
fn place_children(
    mut children: &[Element],
    depth: usize,
    at: [f32; 2],
    parent: Option<Key>,
    path: u64,
    emit: &mut impl FnMut(Key, Option<Key>, Bounds),
) {
    while let Some(first) = children.first() {
        if let Some(branch) = first.branches.get(depth) {
            let count = children
                .iter()
                .take_while(|c| c.branches.get(depth) == Some(branch))
                .count();
            let (group, rest) = children.split_at(count);
            let bounds = group
                .iter()
                .map(|c| Bounds::new(at[0] + c.at[0], at[1] + c.at[1], c.size[0], c.size[1]))
                .reduce(|a, b| a.union(b))
                .unwrap();
            let key = Key::new("frame.branch", next(path, *branch));
            emit(key, parent, bounds);
            place_children(group, depth + 1, at, Some(key), path, emit);
            children = rest;
        } else {
            first.place(at, parent, next(path, first.route), emit);
            children = &children[1..];
        }
    }
}
pub trait CrossAlignment {
    fn value(self) -> (usize, f32);
}
impl CrossAlignment for HorizontalAlignment {
    fn value(self) -> (usize, f32) {
        (
            0,
            match self {
                Self::Leading => 0.,
                Self::Center => 0.5,
                Self::Trailing => 1.,
            },
        )
    }
}
impl CrossAlignment for VerticalAlignment {
    fn value(self) -> (usize, f32) {
        (
            1,
            match self {
                Self::Top => 0.,
                Self::Center => 0.5,
                Self::Bottom => 1.,
                Self::FirstTextBaseline => panic!("baseline requires measured text"),
            },
        )
    }
}
pub struct Frame {
    w: Option<f32>,
    h: Option<f32>,
    anchor: AnchorPoint,
}
impl Frame {
    pub fn new() -> Self {
        Self {
            w: None,
            h: None,
            anchor: AnchorPoint::CENTER,
        }
    }
    pub fn width(mut self, v: f32) -> Self {
        self.w = Some(v);
        self
    }
    pub fn height(mut self, v: f32) -> Self {
        self.h = Some(v);
        self
    }
    pub fn alignment(mut self, a: AnchorPoint) -> Self {
        self.anchor = a;
        self
    }
}
pub trait Children {
    fn append(self, out: &mut Vec<Element>, route: u64);
}
impl Children for Element {
    fn append(mut self, out: &mut Vec<Element>, route: u64) {
        self.route = route;
        out.push(self)
    }
}
impl<C: Children> Children for Group<C> {
    fn append(self, out: &mut Vec<Element>, route: u64) {
        self.0.append(out, route)
    }
}
fn branch(c: impl Children, out: &mut Vec<Element>, route: u64, arm: u64) {
    let first = out.len();
    c.append(out, next(route, arm));
    for c in &mut out[first..] {
        c.branches.insert(0, route);
    }
}
impl<C: Children> Children for Option<C> {
    fn append(self, out: &mut Vec<Element>, route: u64) {
        if let Some(c) = self {
            branch(c, out, route, 1)
        }
    }
}
impl<A: Children, B: Children> Children for Conditional<A, B> {
    fn append(self, out: &mut Vec<Element>, route: u64) {
        match self {
            Self::Then(a) => branch(a, out, route, 1),
            Self::Else(b) => branch(b, out, route, 2),
        }
    }
}
macro_rules! tuple{($($n:ident),+)=>{impl<$($n:Children),+> Children for ($($n,)+){
    fn append(self,out:&mut Vec<Element>,route:u64){let ($($n,)+)=self;let mut index=0; $(index+=1;$n.append(out,next(route,index));)+}
}};}
tuple!(A);
tuple!(A, B);
tuple!(A, B, C);
tuple!(A, B, C, D);
tuple!(A, B, C, D, E);
tuple!(A, B, C, D, E, F);
tuple!(A, B, C, D, E, F, G);
tuple!(A, B, C, D, E, F, G, H);
struct Each<F>(F);
impl<F: FnOnce(&mut Vec<Element>, u64)> Children for Each<F> {
    fn append(self, out: &mut Vec<Element>, r: u64) {
        (self.0)(out, r)
    }
}
pub fn ForEach<I: IntoIterator, C: Children>(
    items: I,
    key: impl Fn(&I::Item) -> Key,
    mut body: impl FnMut(I::Item) -> C,
) -> impl Children {
    Each(move |out: &mut Vec<Element>, r: u64| {
        for item in items {
            let k = key(&item);
            let ns = k.namespace.bytes().fold(r, |p, b| next(p, u64::from(b)));
            body(item).append(out, next(ns, k.value));
        }
    })
}
fn stack(axis: usize, spacing: f32, content: impl Children) -> Element {
    let mut children = vec![];
    content.append(&mut children, 1);
    let cross = 1 - axis;
    let mut size = [0f32; 2];
    for (i, c) in children.iter_mut().enumerate() {
        if i != 0 {
            size[axis] += spacing;
        }
        c.at[axis] += size[axis];
        size[axis] += c.size[axis];
        size[cross] = size[cross].max(c.size[cross]);
    }
    for c in &mut children {
        c.at[cross] += (size[cross] - c.size[cross]) * 0.5;
    }
    let mut e = Element::new(size, children);
    e.stack = Some((axis, 0.5));
    e
}
pub fn VStack(spacing: f32, c: impl Children) -> Element {
    stack(1, spacing, c)
}
pub fn HStack(spacing: f32, c: impl Children) -> Element {
    stack(0, spacing, c)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn replacement_origin_survives_keyed_reorder_and_absent_siblings() {
        fn layout(order: [u64; 2], leading: bool) -> Vec<(Key, Key, f32)> {
            let mut rows = Vec::new();
            let tree = VStack(
                3.,
                (
                    leading.then(empty),
                    ForEach(
                        order,
                        |i| Key::from(*i),
                        |i| {
                            Some(Group((
                                empty()
                                    .frame(Frame::new().height(5.))
                                    .named(Key::new("a", i)),
                                empty()
                                    .frame(Frame::new().height(6.))
                                    .named(Key::new("b", i)),
                            )))
                        },
                    ),
                ),
            );
            tree.visit(&mut |k, parent, r| {
                if k.namespace != "frame.branch" {
                    rows.push((k, parent.unwrap(), r.y))
                }
            });
            rows.sort_by_key(|t| t.0);
            rows
        }
        let a = layout([1, 2], false);
        let b = layout([2, 1], true);
        for ((ka, pa, ya), (kb, pb, yb)) in a.iter().zip(&b) {
            assert_eq!((ka, pa), (kb, pb));
            assert_ne!(ya, yb);
        }
        assert_eq!(a[0].1, a[2].1);
        assert_ne!(a[0].1, a[1].1);
        assert_eq!(
            a[2].2 - a[0].2,
            8.,
            "multi-root branches keep stack spacing"
        );
    }
}
