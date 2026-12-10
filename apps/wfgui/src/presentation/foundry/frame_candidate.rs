//! Virtual page trial: product state chooses the filtered order and sizing.
//! Only admitted item IDs own local ink/hits. An issued page keeps those leases
//! even when the next input reorders the list or retires a card.
use super::{Action, Canvas, Card, Foundry, Grid, Rect, card, paint::CardImage};
use retinue_frame::source::{Changes, Placed};
use retinue_render::damage::{Damage, Region};
use retinue_render::{
    ink::{canvas::CanvasInk, text::FontBindings},
    painter::Painter,
};
use retinue_ui::lowering::fixed::Prepared;
use std::{collections::HashMap, ops::Range, sync::Arc};
pub(super) mod grid;
pub(super) mod root;
use root::Kind;

struct CardUnit {
    data: Card,
    local: Prepared,
    favorite: bool,
    hovered: bool,
    images: Box<[(CardImage, Option<retinue_render::resources::ResourceId>)]>,
}
#[derive(Clone)]
struct Slot {
    unit: Arc<CardUnit>,
    row: usize,
}
#[derive(Clone, PartialEq)]
struct Demand {
    visible: Range<usize>,
    grid: Grid,
    scale: f32,
    layout: u64,
    images: u64,
    hover: Option<usize>,
    favorites: u64,
}
#[derive(Default)]
pub(super) struct Program {
    order: Option<((u32, u32), f32, bool, root::Order)>,
    previous: Option<Demand>,
    slots: Arc<[Slot]>,
    search: String,
    level: Option<u64>,
    fonts: FontBindings,
    canvases: [Arc<CanvasInk>; 3],
}
pub(super) struct Page {
    order: root::Order,
    slots: Arc<[Slot]>,
    first: usize,
    grid: Grid,
    origin: (i32, i32),
    clip: Rect,
    scale: f32,
    controls: Vec<(Action, Rect)>,
    overlay_controls: Vec<(Action, Rect)>,
    canvases: [Arc<CanvasInk>; 3],
}
impl Program {
    pub(super) fn resolve(&mut self, v: &Foundry) -> (Page, usize) {
        assert!(!v.popup_open(), "popup content is not lowered yet");
        let recipe = grid::resolve(v);
        let d = Demand {
            visible: recipe.visible(v.scale, v.count()),
            grid: recipe.grid,
            scale: v.scale,
            layout: v.layout_revision,
            images: v.image_revision,
            hover: v.hovered_card(),
            favorites: v.preferences.favorite_revision(),
        };
        let mut builds = 0;
        if self.previous.as_ref() != Some(&d) {
            self.fonts.reclaim();
            let search = v.search.borrow().text();
            let level = v.snapshot.profile.as_ref().and_then(|p| p.player_level);
            let image_change = self
                .previous
                .as_ref()
                .is_some_and(|old| old.images != d.images);
            let compatible = self.previous.as_ref().is_some_and(|old| {
                old.scale == d.scale
                    && old.grid.width == d.grid.width
                    && old.grid.height == d.grid.height
            }) && search == self.search
                && level == self.level;
            let old: HashMap<_, _> = self
                .slots
                .iter()
                .filter(|_| compatible)
                .map(|s| (s.unit.data.id.as_str(), &s.unit))
                .collect();
            self.slots = d
                .visible
                .clone()
                .map(|index| {
                    let row = v.filtered[index];
                    let card = &v.snapshot.items[row];
                    let hovered = d.hover == Some(index);
                    let favorite = v.preferences.is_favorite(&card.id);
                    let unit = if let Some(&prior) = old.get(card.id.as_str()).filter(|prior| {
                        prior.hovered == hovered
                            && prior.favorite == favorite
                            && prior.data == *card
                            && (!image_change
                                || prior.images.iter().all(|(slot, id)| {
                                    slot.read(v, card).map(|image| image.id()) == *id
                                }))
                    }) {
                        Arc::clone(prior)
                    } else {
                        builds += 1;
                        let layout = card::CardLayout::new(v, card);
                        let mut ink = Canvas::new(v.scale);
                        let mut images = Vec::new();
                        v.record_card_images(&mut ink, card, &layout, |slot, id| {
                            images.push((slot, id));
                        });
                        let title = card::title(v, card, &layout).into();
                        let content =
                            card::Content::new(v, card, index, layout, title, ink.commands.into());
                        Arc::new(CardUnit {
                            data: card.clone(),
                            local: (recipe.prepare)(content, &mut self.fonts),
                            favorite,
                            hovered,
                            images: images.into_boxed_slice(),
                        })
                    };
                    Slot { unit, row }
                })
                .collect();
            self.level = level;
            self.search = search;
            self.previous = Some(d.clone());
        }
        let order = match &self.order {
            Some((size, scale, modal, order))
                if *size == v.size && *scale == v.scale && *modal == v.popup_open() =>
            {
                order.clone()
            }
            _ => {
                let size = Rect {
                    width: v.size.0,
                    height: v.size.1,
                    ..Rect::default()
                };
                let order = root::resolve(card::bounds(size, v.scale), v.popup_open());
                self.order = Some((v.size, v.scale, v.popup_open(), order.clone()));
                order
            }
        };
        let mut page = Page {
            order,
            slots: self.slots.clone(),
            first: d.visible.start,
            grid: d.grid,
            origin: recipe.origin(v.scale),
            clip: recipe.clip(v.scale),
            scale: v.scale,
            controls: v.layout_controls(),
            overlay_controls: vec![],
            canvases: self.canvases.clone(),
        };
        if v.scroll.maximum() > 0. {
            let w = v.px(18.);
            page.overlay_controls.push((
                Action::Scroll,
                Rect {
                    x: v.size.0.saturating_sub(w),
                    y: v.viewport.y,
                    width: w,
                    height: v.viewport.height,
                },
            ));
        }
        let mut toolbar = Canvas::new(v.scale);
        let mut over = Canvas::new(v.scale);
        v.paint_toolbar(&mut toolbar, Default::default(), page.hit(v, v.pointer));
        v.paint_overlays(&mut over, Default::default(), |_| None);
        for (prior, canvas) in self
            .canvases
            .iter_mut()
            .zip([v.background_canvas(), toolbar, over])
        {
            *prior = CanvasInk::resolve(Some(prior), &canvas.commands, v.scale, &mut self.fonts);
        }
        page.canvases = self.canvases.clone();
        (page, builds)
    }
}
impl Page {
    pub(super) fn translated(
        &self,
        next: &Self,
    ) -> Option<retinue_frame::surface::repair::output::Translation> {
        use retinue_frame::surface::repair::output::{Move, Plane};
        if self.origin == next.origin
            || self.scale != next.scale
            || self.grid != next.grid
            || self.order.layers != next.order.layers
        {
            return None;
        }
        let delta = (
            next.origin.0.checked_sub(self.origin.0)?,
            next.origin.1.checked_sub(self.origin.1)?,
        );
        let m = Move::clipped(self.clip, next.clip, delta)?;
        let mut plane = Plane::new(m);
        for layer in self.order.layers.iter() {
            match layer.kind {
                Kind::Background => {
                    if self.canvases[0].uniform_at(m.from)? != next.canvases[0].uniform_at(m.to)? {
                        return None;
                    }
                }
                Kind::Toolbar | Kind::Overlays => {
                    let i = if layer.kind == Kind::Toolbar { 1 } else { 2 };
                    plane.exclude(
                        self.canvases[i].coverage((0, 0), m.from),
                        next.canvases[i].coverage((0, 0), m.to),
                    );
                }
                Kind::Grid => plane.ordered(
                    (self.first..).zip(self.placed_cards()),
                    (next.first..).zip(next.placed_cards()),
                ),
                // No emitted ink in the current direct Filter slot.
                Kind::Filters => (),
            }
        }
        Some(plane.finish())
    }
    pub(super) fn changes(&self, next: &Self) -> Damage {
        self.changes_with(next, true)
    }
    pub(super) fn changes_with(&self, next: &Self, local_ink: bool) -> Damage {
        if self.scale != next.scale || self.order.layers != next.order.layers {
            return Damage::Full;
        }
        let mut changed = Changes::default();
        let placed = |p: &Self, i: usize| p.canvases[i].coverage((0, 0), p.order.clip(p.scale));
        for i in 0..3 {
            changed.ordered(
                [Placed {
                    product: self.canvases[i].as_ref(),
                    origin: (0, 0),
                    coverage: placed(self, i),
                    opacity: 255,
                }],
                [Placed {
                    product: next.canvases[i].as_ref(),
                    origin: (0, 0),
                    coverage: placed(next, i),
                    opacity: 255,
                }],
            );
        }
        if self.origin != next.origin
            || self.grid != next.grid
            || self.first != next.first
            || self.clip != next.clip
        {
            changed.include(self.clip);
            changed.include(next.clip);
        } else if !Arc::ptr_eq(&self.slots, &next.slots) {
            if local_ink && self.slots.len() == next.slots.len() {
                for (i, (a, b)) in self.slots.iter().zip(next.slots.iter()).enumerate() {
                    if !Arc::ptr_eq(&a.unit, &b.unit) {
                        a.unit.local.changed_ink(
                            &b.unit.local,
                            self.at(self.first + i),
                            self.clip,
                            |r| changed.include(r),
                        );
                    }
                }
            } else {
                changed.ordered(self.placed_cards(), next.placed_cards());
            }
        }
        changed.finish()
    }
    fn placed_cards(&self) -> impl Iterator<Item = Placed<'_, Prepared>> {
        self.slots.iter().enumerate().map(|(i, slot)| {
            let at = self.at(self.first + i);
            Placed {
                product: &slot.unit.local,
                origin: at,
                coverage: slot.unit.local.coverage(at, self.clip),
                opacity: 255,
            }
        })
    }
    fn at(&self, index: usize) -> (i32, i32) {
        let (x, y) = self.grid.origin(index);
        (self.origin.0 + x as i32, self.origin.1 + y as i32)
    }
    pub(super) fn hit(&self, model: &Foundry, point: (f64, f64)) -> Option<Action> {
        if !self.order.clip(self.scale).contains(point.0, point.1) {
            return None;
        }
        let controls = |items: &[(Action, Rect)]| {
            items
                .iter()
                .rev()
                .find(|(_, r)| r.contains(point.0, point.1))
                .map(|p| p.0)
        };
        self.order
            .layers
            .iter()
            .rev()
            .filter(|l| l.hits)
            .find_map(|l| match l.kind {
                Kind::Overlays => controls(&self.overlay_controls),
                Kind::Toolbar => controls(&self.controls),
                Kind::Grid => self.grid_hit(model, point),
                Kind::Filters | Kind::Background => None,
            })
    }
    fn grid_hit(&self, model: &Foundry, point: (f64, f64)) -> Option<Action> {
        if self.clip.contains(point.0, point.1) {
            let x = point.0 - f64::from(self.origin.0);
            let y = point.1 - f64::from(self.origin.1);
            if x >= 0. && y >= 0. {
                let col = x as usize / (self.grid.width + self.grid.gap).max(1) as usize;
                let index = (y as usize / self.grid.stride() as usize) * self.grid.columns + col;
                if col < self.grid.columns
                    && let Some(i) = index.checked_sub(self.first)
                    && let Some(slot) = self.slots.get(i)
                    && let Some(key) =
                        slot.unit
                            .local
                            .hit(self.at(index), self.scale, self.clip, point)
                {
                    let old = match key.namespace {
                        "foundry.favorite" => Action::Favorite(slot.row),
                        "foundry.component" => Action::Component(slot.row, key.value as usize),
                        "foundry.component.relic" => {
                            Action::ComponentRelic(slot.row, key.value as usize)
                        }
                        _ => panic!("unbound card action {key:?}"),
                    };
                    return card::bind_action(
                        &model.snapshot.items,
                        &slot.unit.data,
                        slot.row,
                        old,
                    );
                }
            }
        }
        None
    }
    pub(super) fn paint(&self, p: &mut Painter<'_>) {
        self.issue(p, None)
    }
    pub(super) fn issue(&self, p: &mut Painter<'_>, repair: Option<&Region>) {
        if let Some(region) = repair {
            p.repair(region);
        }
        self.replay(p, repair);
    }
    pub(super) fn replay(&self, p: &mut Painter<'_>, repair: Option<&Region>) -> usize {
        p.clear();
        p.viewport(self.order.clip(self.scale), (0, 0), |p| {
            let mut issued_cards = 0;
            for layer in self.order.layers.iter() {
                match layer.kind {
                    Kind::Background | Kind::Toolbar | Kind::Overlays => {
                        let slot = match layer.kind {
                            Kind::Background => 0,
                            Kind::Toolbar => 1,
                            _ => 2,
                        };
                        let ink = &self.canvases[slot];
                        if repair.is_none_or(|r| {
                            r.intersects(ink.coverage((0, 0), self.order.clip(self.scale)))
                        }) {
                            ink.issue(p, (0, 0));
                        }
                    }
                    Kind::Grid => {
                        for (i, slot) in self.slots.iter().enumerate() {
                            let at = self.at(self.first + i);
                            if repair.is_some_and(|r| {
                                !r.intersects(slot.unit.local.coverage(at, self.clip))
                            }) {
                                continue;
                            }
                            slot.unit.local.paint(p, at, self.scale, self.clip);
                            issued_cards += 1;
                        }
                    }
                    Kind::Filters => (),
                }
            }
            issued_cards
        })
    }
}
