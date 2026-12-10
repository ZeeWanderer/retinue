//! Direct lowering vocabulary for the Settings width-proposed content subtree.
//! The four production view bodies supply the ordering, branches, styles and
//! layout operands. No retained view graph or shipping geometry is consulted.
#![allow(non_snake_case)]

use super::super::{Kind, row_layout::RowLayout};
use super::{BoxF, Button, Content, Element, FontScope, Label, LabelMeaning, Measured, art::Panel};
use retinue_frame::flow::{Lane, Stack};
use retinue_render::{Bounds, Color, Key, painter::CachedFont};
use retinue_ui::{
    authoring::{Conditional, Group},
    drawing::text::{TextAlignment, TextStyle},
    layout::{Insets, LayoutSize},
};
use std::{rc::Rc, sync::Arc};

pub(crate) struct Output<'a> {
    kinds: &'a [Kind],
    text: retinue_ui::lowering::text::TextPass<'a>,
    elements: Vec<Element>,
    controls: Vec<Button>,
}
pub(super) fn content(
    view: &impl Authored,
    kinds: &[Kind],
    width: f32,
    fonts: &FontScope,
) -> Measured {
    let mut slots = fonts.0.labels.borrow_mut();
    let mut bindings = fonts.0.fonts.borrow_mut();
    let mut out = Output {
        kinds,
        text: slots.measure(&mut bindings),
        elements: vec![],
        controls: vec![],
    };
    let h = view.lower().place(
        &mut out,
        Lane {
            x: 0.,
            y: 0.,
            width,
        },
    );
    Measured(Arc::new(Content {
        elements: out.elements,
        controls: out.controls,
        height: h.round() as u32,
    }))
}

pub(crate) trait Authored {
    fn lower(&self) -> impl Node + '_;
}
pub(crate) trait Node: Sized {
    fn place(self, out: &mut Output<'_>, lane: Lane) -> f32;
    // Direct issue demands no by-name geometry lookups. Interactive slots
    // carry the actual action key; names alone don't require a second index.
    fn named(self, _: Key) -> Self {
        self
    }
    fn padding(self, i: Insets) -> impl Node {
        Placer(move |out: &mut Output<'_>, l: Lane| {
            let child = Lane {
                x: l.x + i.left,
                y: l.y + i.top,
                width: (l.width - i.left - i.right).max(0.),
            };
            i.top + self.place(out, child) + i.bottom
        })
    }
    fn background(self, slot: Slot) -> impl Node {
        Placer(move |out: &mut Output<'_>, l: Lane| {
            let at = out.elements.len();
            slot.emit(out, l, 0.);
            let height = self.place(out, l);
            let Element::Panel(rect, _) = &mut out.elements[at] else {
                panic!("background must be a panel")
            };
            rect.h = height;
            height
        })
    }
    fn frame(self, _: FillWidth) -> Self {
        self
    }
}
struct Placer<F>(F);
impl<F: FnOnce(&mut Output<'_>, Lane) -> f32> Node for Placer<F> {
    fn place(self, o: &mut Output<'_>, l: Lane) -> f32 {
        (self.0)(o, l)
    }
}
pub(crate) fn compose(v: impl Authored) -> impl Node {
    Placer(move |o: &mut Output<'_>, l| v.lower().place(o, l))
}
pub(crate) trait Children {
    fn append(self, out: &mut Output<'_>, stack: &mut Stack);
}
impl<N: Node> Children for N {
    fn append(self, out: &mut Output<'_>, stack: &mut Stack) {
        stack.child(|l| self.place(out, l));
    }
}
impl<A: Children, B: Children> Children for Conditional<A, B> {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        match self {
            Self::Then(a) => a.append(o, s),
            Self::Else(b) => b.append(o, s),
        }
    }
}
impl<A: Children> Children for Option<A> {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        if let Some(a) = self {
            a.append(o, s)
        }
    }
}
impl<C: Children> Children for Group<C> {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        self.0.append(o, s)
    }
}
impl<C: Children> Children for (C,) {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        self.0.append(o, s)
    }
}
impl<A: Children, B: Children> Children for (A, B) {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        self.0.append(o, s);
        self.1.append(o, s)
    }
}
struct Each<I>(I);
impl<C: Children, I: Iterator<Item = C>> Children for Each<I> {
    fn append(self, o: &mut Output<'_>, s: &mut Stack) {
        for item in self.0 {
            item.append(o, s)
        }
    }
}
pub(crate) fn ForEach<I: IntoIterator, K: Into<Key>, C: Children>(
    items: I,
    _key: impl Fn(I::Item) -> K,
    body: impl FnMut(I::Item) -> C,
) -> impl Children {
    // This direct traversal never reconciles collection instances.
    Each(items.into_iter().map(body))
}
pub(crate) struct VStack<C>(pub(crate) f32, pub(crate) C);
impl<C: Children> VStack<C> {
    pub(crate) fn stretch_children(self) -> impl Node {
        Placer(move |o: &mut Output<'_>, l| {
            let mut s = Stack::new(l, self.0);
            self.1.append(o, &mut s);
            s.height()
        })
    }
}

pub(crate) struct TextLeaf(String, TextStyle, Option<Key>);
pub(crate) fn Text(s: String) -> TextLeaf {
    TextLeaf(s, TextStyle::default(), None)
}
impl TextLeaf {
    pub(crate) fn font(mut self, f: Rc<CachedFont>) -> Self {
        self.1.font = f;
        self
    }
    pub(crate) fn font_size(mut self, s: f32) -> Self {
        self.1.size = s;
        self
    }
    pub(crate) fn color(mut self, c: Color) -> Self {
        self.1.color = c;
        self
    }
}
impl Node for TextLeaf {
    fn named(mut self, key: Key) -> Self {
        self.2 = Some(key);
        self
    }
    fn place(self, o: &mut Output<'_>, l: Lane) -> f32 {
        let key = self
            .2
            .expect("Settings labels declare their semantic identity");
        let Kind::Text { heading, .. } = o.kinds[key.value as usize] else {
            unreachable!()
        };
        let value: Arc<str> = self.0.into();
        let retinue_ui::lowering::text::MeasuredText { height, runs } = o
            .text
            .layout(key, &value, &self.1, l.width, TextAlignment::Leading)
            .unwrap();
        o.elements.push(Element::Label(
            BoxF {
                x: l.x,
                y: l.y,
                w: l.width,
                h: height,
            },
            Label {
                runs,
                height,
                ink: self.1.color.bgra(),
            },
            LabelMeaning {
                key: key.value,
                heading,
                text: value,
            },
        ));
        height
    }
}

pub(crate) struct Frame;
pub(crate) struct Height(f32);
pub(crate) struct FillWidth;
pub(crate) struct Fixed {
    width: Option<f32>,
    height: f32,
}
impl Frame {
    pub(crate) fn new() -> Self {
        Self
    }
    pub(crate) fn fill_width(self) -> FillWidth {
        FillWidth
    }
    pub(crate) fn height(self, h: f32) -> Height {
        Height(h)
    }
}
impl Height {
    pub(crate) fn fill_width(self) -> Fixed {
        Fixed {
            width: None,
            height: self.0,
        }
    }
}
pub(crate) fn frame(w: f32, h: f32) -> Fixed {
    Fixed {
        width: Some(w),
        height: h,
    }
}
pub(crate) struct Slot(Key);
pub(crate) fn slot(k: Key) -> Slot {
    Slot(k)
}
impl Slot {
    fn emit(self, o: &mut Output<'_>, l: Lane, h: f32) {
        let r = BoxF {
            x: l.x,
            y: l.y,
            w: l.width,
            h,
        };
        match &o.kinds[self.0.value as usize] {
            Kind::Group => o.elements.push(Element::Panel(r, Panel::Group)),
            Kind::Separator => o.elements.push(Element::Panel(r, Panel::Separator)),
            Kind::Button { action, enabled } => {
                o.elements.push(Element::Button(o.controls.len()));
                o.controls.push(Button {
                    action: *action,
                    enabled: *enabled,
                    bounds: r,
                });
            }
            _ => panic!("not a painted Settings slot"),
        }
    }
    pub(crate) fn frame(self, dims: Fixed) -> SizedSlot {
        SizedSlot(self, dims)
    }
}
pub(crate) struct SizedSlot(Slot, Fixed);
impl Node for SizedSlot {
    fn place(self, o: &mut Output<'_>, l: Lane) -> f32 {
        self.0.emit(
            o,
            Lane {
                width: self.1.width.unwrap_or(l.width),
                ..l
            },
            self.1.height,
        );
        self.1.height
    }
}

pub(crate) fn LayoutView(
    row: RowLayout,
    (labels, button): (impl Node, Option<SizedSlot>),
) -> impl Node {
    Placer(move |o: &mut Output<'_>, l: Lane| {
        let width = row.label_width(l.width);
        let before = o.elements.len();
        let labels_h = labels.place(
            o,
            Lane {
                x: 0.,
                y: 0.,
                width,
            },
        );
        let button_h = button.as_ref().map_or(0., |b| b.1.height);
        let h = row.row_height(labels_h, button_h);
        let bounds = Bounds::new(l.x, l.y, l.width, h);
        let origin = row.at(bounds, LayoutSize::new(width, labels_h), false);
        for e in &mut o.elements[before..] {
            let (x, y) = match e {
                Element::Label(r, _, _) | Element::Panel(r, _) => (&mut r.x, &mut r.y),
                Element::Button(index) => {
                    let r = &mut o.controls[*index].bounds;
                    (&mut r.x, &mut r.y)
                }
            };
            *x += origin.x;
            *y += origin.y;
        }
        if let Some(button) = button {
            let w = button.1.width.expect("row action needs intrinsic width");
            let b = row.at(bounds, LayoutSize::new(w, button_h), true);
            button.place(
                o,
                Lane {
                    x: b.x,
                    y: b.y,
                    width: w,
                },
            );
        }
        h
    })
}
