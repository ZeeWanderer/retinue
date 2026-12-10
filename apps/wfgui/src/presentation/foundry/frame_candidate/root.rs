//! Compile only surface placement here. Each named child owns its own content;
//! moving the grid is not a reason to visit toolbar or overlay descendants.
#![allow(non_snake_case)]
use retinue_render::{Bounds, Key};
use retinue_ui::layout::anchors::AnchorPoint;

#[derive(Clone, Copy)]
pub(crate) struct Read<T>(T);
impl<T: Copy> Read<T> {
    pub(crate) fn get(self) -> T {
        self.0
    }
}
#[derive(Clone, Copy)]
pub(crate) struct Model {
    pub(crate) area: Read<Bounds>,
    pub(crate) modal: Read<bool>,
    pub(crate) background_paint: Read<Kind>,
}
pub(crate) struct Inputs(pub(crate) Model);
pub(crate) trait Authored {
    fn lower(&self) -> impl Node + '_;
}
pub(crate) trait Node {
    fn finish(self) -> Order;
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Kind {
    Background,
    Toolbar,
    Grid,
    Overlays,
    Filters,
}
#[derive(Clone, Copy, PartialEq)]
pub(crate) struct Layer {
    pub(super) kind: Kind,
    pub(super) hits: bool,
}
impl Layer {
    pub(crate) fn named(self, _: Key) -> Self {
        self
    }
    pub(crate) fn hit_testing(mut self, enabled: bool) -> Self {
        self.hits = enabled;
        self
    }
}
pub(crate) fn Canvas(kind: Kind) -> Layer {
    Layer { kind, hits: false }
}
pub(crate) trait Child {
    fn layer(self) -> Layer;
}
macro_rules! slot {
    ($child:ident,$kind:ident) => {
        pub(crate) struct $child {
            pub(crate) model: Model,
        }
        impl Child for $child {
            fn layer(self) -> Layer {
                let _inputs = self.model;
                Layer {
                    kind: Kind::$kind,
                    hits: true,
                }
            }
        }
    };
}
slot!(ToolbarView, Toolbar);
slot!(GridView, Grid);
slot!(OverlaysView, Overlays);
slot!(FiltersView, Filters);
pub(crate) fn compose(child: impl Child) -> Layer {
    child.layer()
}
pub(crate) fn frame(w: f32, h: f32) -> Bounds {
    Bounds::new(0., 0., w, h)
}
#[derive(Clone)]
pub(crate) struct Order {
    pub(super) layers: std::sync::Arc<[Layer]>,
    bounds: Bounds,
}
pub(crate) fn ZStack<const N: usize>(items: impl Into<[Layer; N]>) -> Order {
    Order {
        layers: std::sync::Arc::from(items.into()),
        bounds: Bounds::default(),
    }
}
impl Order {
    pub(super) fn clip(&self, scale: f32) -> retinue_render::Rect {
        let p = self.bounds.pixels(scale);
        retinue_render::Rect {
            x: 0,
            y: 0,
            width: p.width,
            height: p.height,
        }
    }
    pub(crate) fn alignment(self, at: AnchorPoint) -> Self {
        assert_eq!(at, AnchorPoint::TOP_LEADING);
        self
    }
    pub(crate) fn frame(mut self, bounds: Bounds) -> Self {
        self.bounds = bounds;
        self
    }
}
impl Node for Order {
    fn finish(self) -> Self {
        self
    }
}
pub(super) fn resolve(area: Bounds, modal: bool) -> Order {
    Inputs(Model {
        area: Read(area),
        modal: Read(modal),
        background_paint: Read(Kind::Background),
    })
    .lower()
    .finish()
}
