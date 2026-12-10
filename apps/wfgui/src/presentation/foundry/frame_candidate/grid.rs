//! Resolve the original grid/viewport bodies from product sizing and a typed
//! item source. Resolving placement never needs to look inside a card.
#![allow(non_snake_case)]
use super::super::{Foundry, card};
use retinue_ui::lowering::fixed::{self, Prepared};
use retinue_ui::{
    Bounds, Key, Rect, authoring::ItemView, grid::Grid, layout::LayoutSize, state::State,
};

#[derive(Clone, Copy)]
pub(crate) struct Value<T>(T);
impl<T: Copy> Value<T> {
    pub(crate) fn get(&self) -> T {
        self.0
    }
}
#[derive(Clone, Copy)]
pub(crate) struct Model {
    pub(crate) viewport: Value<Bounds>,
    pub(crate) offset: Value<(f32, f32)>,
    pub(crate) grid: Value<Grid>,
    extent: (f32, f32),
    pub(crate) cards: Source,
}
impl Model {
    pub(crate) fn content_extent(&self) -> (f32, f32) {
        self.extent
    }
}
pub(crate) struct Root {
    pub(crate) model: Model,
}
pub(crate) struct GridContentView {
    pub(crate) model: Model,
}
pub(crate) trait Authored {
    fn lower(&self) -> impl Node + '_;
}
pub(crate) trait Node {
    fn finish(self) -> Recipe;
}
pub(crate) fn compose(v: impl Authored) -> Recipe {
    v.lower().finish()
}
pub(crate) fn frame(w: f32, h: f32) -> (f32, f32) {
    (w, h)
}
#[derive(Clone, Copy)]
pub(crate) struct Source;
type Prepare = fn(card::Content, &mut retinue_render::ink::text::FontBindings) -> Prepared;
pub(crate) fn ItemViews<V: ItemView<Item = card::Content> + fixed::Authored>(_: Source) -> Prepare {
    |c, fonts| {
        let size = LayoutSize::new(c.frame.width, c.frame.height);
        let scale = c.scale;
        // This identity is local to one item, not its position in the collection.
        Prepared::new(
            &V::from_item(Key::new("foundry.card", 0), State::new(c)),
            size,
            scale,
            fonts,
        )
    }
}
pub(crate) struct LayoutView {}
impl LayoutView {
    pub(crate) fn new(grid: Grid, (prepare,): (Prepare,)) -> Recipe {
        Recipe {
            grid,
            prepare,
            extent: (0., 0.),
            viewport: Bounds::default(),
            position: (0., 0.),
        }
    }
}
pub(crate) struct Recipe {
    pub(super) grid: Grid,
    pub(super) prepare: Prepare,
    extent: (f32, f32),
    viewport: Bounds,
    position: (f32, f32),
}
impl Recipe {
    pub(crate) fn frame(mut self, size: (f32, f32)) -> Self {
        self.extent = size;
        self
    }
    pub(crate) fn named(self, _: Key) -> Self {
        self
    }
    pub(super) fn clip(&self, s: f32) -> Rect {
        let b = self.viewport.pixels(s);
        Rect {
            x: b.x.max(0) as u32,
            y: b.y.max(0) as u32,
            width: b.width,
            height: b.height,
        }
    }
    pub(super) fn origin(&self, s: f32) -> (i32, i32) {
        (
            Bounds::pixel_position(self.viewport.x - self.position.0, s),
            Bounds::pixel_position(self.viewport.y - self.position.1, s),
        )
    }
    pub(super) fn visible(&self, s: f32, count: usize) -> std::ops::Range<usize> {
        let top = Bounds::pixel_position(self.position.1, s).max(0) as u32;
        let bottom =
            Bounds::pixel_position(self.position.1 + self.viewport.height, s).max(0) as u32;
        let bottom = bottom.min((self.extent.1 * s).round() as u32);
        self.grid.visible(count, top, bottom.saturating_sub(top), 0)
    }
}
impl Node for Recipe {
    fn finish(self) -> Self {
        self
    }
}
pub(crate) struct ScrollViewport(Recipe);
impl ScrollViewport {
    pub(crate) fn new(r: Recipe) -> Self {
        Self(r)
    }
    pub(crate) fn axes(self, axis: retinue_ui::authoring::ScrollAxes) -> Self {
        assert_eq!(axis, retinue_ui::authoring::ScrollAxes::Both);
        self
    }
    pub(crate) fn position(mut self, x: f32, y: f32) -> Self {
        self.0.position = (x, y);
        self
    }
    pub(crate) fn frame(mut self, (w, h): (f32, f32)) -> Self {
        self.0.viewport.width = w;
        self.0.viewport.height = h;
        self
    }
    pub(crate) fn offset(mut self, x: f32, y: f32) -> Recipe {
        self.0.viewport.x = x;
        self.0.viewport.y = y;
        self.0
    }
}
pub(super) fn resolve(v: &Foundry) -> Recipe {
    let vp = v.scroll_viewport();
    Root {
        model: Model {
            viewport: Value(card::bounds(vp.bounds, v.scale)),
            grid: Value(v.grid),
            cards: Source,
            extent: (
                vp.content_width() as f32 / v.scale,
                v.grid.content_height(v.count()) as f32 / v.scale,
            ),
            offset: Value((
                vp.padding.left as f32 / v.scale,
                (vp.padding.top as f32 - v.offset as f32) / v.scale,
            )),
        },
    }
    .lower()
    .finish()
}
