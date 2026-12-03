use super::artwork::Artwork;
use super::evaluate_model::{EvaluateModel, number};
use super::evaluate_view::EvaluateView;
use crate::data::evaluation::{Evaluation, Item, ListingSort, Profile};
use retinue_render::{
    CacheHint, Key, LayerPolicy,
    damage::Damage,
    painter::{CachedFont, Painter, TextLine, css_rgba as rgba},
};
use retinue_ui::drawing::text::{text_width, wrap_text};
use retinue_ui::{
    Rect,
    authoring::View,
    drawing::{PixelCanvas as Canvas, PixelLayers as Recording},
    input::{Activation, ControlRegion, Controls, PointerPhase},
    ir::InstanceGraph,
    line_edit::{Colors, LineEdit},
    runtime::ViewSurface as Surface,
    state::State,
};
use std::{cell::RefCell, rc::Rc};

#[cfg(test)]
mod movement_benchmark;
mod plaques;
mod prices;
#[cfg(test)]
mod replay_benchmark;
mod results;
mod reveal;
#[cfg(test)]
mod scheduling_benchmark;

pub(super) const MAIN: f32 = 424.0;
pub(super) const CONTENT: f32 = 400.0;
pub(super) const RAIL: f32 = 132.0;
const ITEM_TEXT_SIZE: f32 = 14.4;
const ITEM_SEPARATOR: u32 = 10;
const ITEM_LABEL: [u8; 4] = rgba(127, 127, 127, 255);
const ITEM_VALUE: [u8; 4] = rgba(255, 255, 255, 255);
const INK: [u8; 4] = rgba(230, 230, 223, 255);
const MUTED: [u8; 4] = rgba(159, 157, 138, 255);
const BORDER: [u8; 4] = rgba(71, 69, 56, 255);
const ACCENT: [u8; 4] = rgba(255, 227, 199, 255);
const PANEL: [u8; 4] = rgba(17, 17, 14, 255);
const BLUE: [u8; 4] = rgba(136, 136, 255, 255);

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Target {
    Close,
    Drag,
    Menu(Menu),
    Option(Menu, usize),
    Popup,
    DismissMenu,
    Level,
    Condition(usize),
    LevelMinimum,
    LevelMaximum,
    Sort(ListingSort),
    Base,
    Profile(Profile),
    Clear,
    Modifier(usize),
    ReadOnlyModifier(usize),
    Include(usize),
    Minimum(usize),
    Maximum(usize),
    Search,
    Trade,
    TradeLink,
    Listing(usize),
    Results,
    ResultsScrollbar,
    ItemScroll,
    EstimateInfo,
    EstimateAmount,
    RateBudget,
    ListingCurrency(usize),
    TradeMethod(usize),
    ScaleDown,
    ScaleUp,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Menu {
    Settings,
    League,
    Rarity,
    Status,
    Currency,
    Indexed,
}

impl Menu {
    pub fn key(self) -> &'static str {
        match self {
            Self::Settings => "",
            Self::League => "league",
            Self::Rarity => "rarity",
            Self::Status => "status",
            Self::Currency => "currency",
            Self::Indexed => "indexed",
        }
    }

    pub fn choices(self, model: &EvaluateModel) -> impl Iterator<Item = (Option<&str>, &str)> {
        let evaluation = model.evaluation.as_ref();
        let leagues = evaluation
            .filter(|_| self == Self::League)
            .map(|e| e.leagues.as_slice())
            .unwrap_or_default();
        let options = evaluation
            .and_then(|e| e.search_options.get(self.key()))
            .map(Vec::as_slice)
            .unwrap_or_default();
        leagues
            .iter()
            .map(|l| (Some(l.id.as_str()), l.text.as_str()))
            .chain(options.iter().map(|o| (o.id.as_deref(), o.text.as_str())))
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Hit {
    pub target: Target,
    pub rect: Rect,
}

#[derive(Clone, Copy)]
pub struct Frame {
    pub size: (u32, u32),
    pub scale: f32,
    pub zoom: f32,
    pub phase: f32,
}

#[derive(Default)]
pub struct Interaction {
    pub hover: Option<Target>,
    pub focus: Option<Target>,
    pub selecting: bool,
    pub tooltip: bool,
    pub menu: Option<Menu>,
    pub menu_anchor: Option<Rect>,
    pub menu_scroll: usize,
    pub scroll: usize,
    pub listing_grab: Option<f64>,
    pub item_scroll: usize,
    pub position: Option<(u32, u32)>,
    pub drag: Option<(f64, f64, u32, u32)>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Node {
    Root,
    Main,
    Bar,
    Content,
    Card,
    Header,
    Item,
    Row(usize),
    Profiles,
    Estimate,
    Error,
    Search,
    Status,
    ResultFilters,
    Table,
    Listings,
    Footer,
    RateBudget,
    SearchBranch,
    ResultsBranch,
}

impl From<Node> for Key {
    fn from(node: Node) -> Self {
        if let Node::Row(index) = node {
            return Self::new("evaluate.layout.row", index as u64);
        }
        let id = match node {
            Node::Root => 0,
            Node::Main => 1,
            Node::Bar => 2,
            Node::Content => 3,
            Node::Card => 4,
            Node::Header => 5,
            Node::Item => 6,
            Node::Profiles => 7,
            Node::Estimate => 8,
            Node::Error => 9,
            Node::Search => 10,
            Node::Status => 11,
            Node::ResultFilters => 12,
            Node::Table => 13,
            Node::Listings => 14,
            Node::Footer => 15,
            Node::RateBudget => 16,
            Node::SearchBranch => 17,
            Node::ResultsBranch => 18,
            Node::Row(_) => unreachable!(),
        };
        Self::new("evaluate.layout", id)
    }
}

struct Layout(Vec<retinue_ui::motion::Presented>, (u32, u32));

impl Layout {
    fn find_bounds(&self, node: Node) -> Option<Rect> {
        let key = Key::from(node);
        self.0
            .iter()
            .find(|node| node.live && node.key == key)
            .map(|node| node.recording_bounds(1.))
    }

    fn bounds(&self, node: Node) -> Rect {
        self.find_bounds(node).expect("Evaluate layout node")
    }

    fn visible_bounds(&self, node: Node) -> Rect {
        self.bounds(node).intersection(Rect {
            width: self.1.0,
            height: self.1.1,
            ..Rect::default()
        })
    }
}

impl Interaction {
    pub fn close_popup(&mut self) -> bool {
        let open = self.menu.is_some();
        self.menu = None;
        self.menu_anchor = None;
        self.menu_scroll = 0;
        open
    }

    pub fn focus_field(&mut self, target: Target, model: &EvaluateModel) -> bool {
        if matches!(target, Target::LevelMinimum | Target::LevelMaximum) {
            if model.level.enabled {
                self.focus = Some(target);
                return true;
            }
            return false;
        }
        let index = match target {
            Target::Minimum(index) | Target::Maximum(index) => index,
            _ => return false,
        };
        if !model
            .filters
            .get(index)
            .is_some_and(|filter| filter.enabled)
        {
            return false;
        }
        self.focus = Some(target);
        true
    }

    pub fn leave_panel(&mut self) {
        self.hover = None;
        self.focus = None;
        self.selecting = false;
        self.listing_grab = None;
        self.tooltip = false;
    }
}

pub struct EvaluatePanel {
    pub currencies: std::collections::BTreeMap<String, crate::domain::currency::Icon>,
    ui: Rc<CachedFont>,
    ui_bold: Rc<CachedFont>,
    ui_semibold: Rc<CachedFont>,
    item: Rc<CachedFont>,
    wrapped: Option<WrappedRows>,
    composition: Surface,
    layout_scene: RefCell<InstanceGraph>,
    presentation: retinue_ui::motion::PresentationScope,
    layout_inputs: State<EvaluateView>,
    layout_execution: Option<retinue_ui::runtime::LayoutExecution>,
    editor_bounds: Option<Rect>,
    artwork: Artwork,
    pub hits: Vec<Hit>,
    previous_hits: Vec<Hit>,
    input: Controls<(Target, usize)>,
    #[cfg(test)]
    input_publications: usize,
    pointer: (f64, f64),
    prepared: Option<Frame>,
    pub bounds: Rect,
    pub panel: Rect,
    pub item_rows: usize,
    pub visible_listings: usize,
    listing_bar: Option<results::ListingBar>,
    pub visible_options: usize,
    pub editor: LineEdit,
    pub preview_time: Option<u64>,
    render_budget: std::num::NonZeroU32,
    #[cfg(test)]
    render_threads: u32,
    #[cfg(test)]
    paint_profile: [u64; 2],
    scale: f32,
    animation: Damage,
    reveal: reveal::Reveal,
    prediction_since: Option<std::time::Instant>,
    budget_fill: (f32, bool),
    time: u64,
    age_deadline: Option<u64>,
}

impl EvaluatePanel {
    pub fn pointer_regions(&self) -> Vec<Rect> {
        std::iter::once(self.panel)
            .chain(self.hits.iter().map(|hit| hit.rect))
            .collect()
    }
    fn shield_popup(&mut self) {
        self.hits
            .extend(self.pointer_regions().into_iter().map(|rect| Hit {
                target: Target::DismissMenu,
                rect,
            }));
    }
    pub fn new() -> Result<Self, String> {
        let render_budget = retinue_render::painter::render_thread_budget(4);
        let mut composition = Surface::with_layers(
            retinue_render::ResidencyPolicy::overlay(0),
            LayerPolicy::overlay(),
        );
        composition.set_render_host(retinue_render::RenderHost::new(
            retinue_render::HostPolicy {
                threads: render_budget.get(),
                ..retinue_render::HostPolicy::overlay()
            },
        ));
        let ui = Rc::new(
            CachedFont::from_bytes(
                include_bytes!(concat!(
                    env!("CARGO_MANIFEST_DIR"),
                    "/assets/Lato-Regular.ttf"
                ))
                .as_slice(),
            )
            .map_err(|e| e.to_string())?,
        );
        let editor = LineEdit::new(&ui).map_err(|error| error.to_string())?;
        let layout_inputs = State::<EvaluateView>::default();
        let inputs = layout_inputs.clone();
        let mut layout_scene = InstanceGraph::with_host_routed_input();
        let presentation = retinue_ui::motion::PresentationScope::new([
            Node::SearchBranch.into(),
            Node::ResultsBranch.into(),
        ]);
        let scope = presentation.clone();
        let root = layout_scene.mount_body(
            move |cx| {
                scope.capture(cx);
                inputs.read().body(cx)
            },
            Default::default(),
        )?;
        layout_scene.set_root(Some(root))?;
        Ok(Self {
            currencies: Default::default(),
            ui,
            ui_bold: Rc::new(
                CachedFont::from_bytes(
                    include_bytes!(concat!(env!("CARGO_MANIFEST_DIR"), "/assets/Lato-Bold.ttf"))
                        .as_slice(),
                )
                .map_err(|e| e.to_string())?,
            ),
            ui_semibold: Rc::new(
                CachedFont::from_bytes(
                    include_bytes!(concat!(
                        env!("CARGO_MANIFEST_DIR"),
                        "/assets/Lato-Semibold.ttf"
                    ))
                    .as_slice(),
                )
                .map_err(|e| e.to_string())?,
            ),
            item: Rc::new(
                CachedFont::from_bytes(
                    include_bytes!(concat!(
                        env!("CARGO_MANIFEST_DIR"),
                        "/assets/Fontin-SmallCaps.ttf"
                    ))
                    .as_slice(),
                )
                .map_err(|e| e.to_string())?,
            ),
            composition,
            wrapped: None,
            layout_scene: RefCell::new(layout_scene),
            presentation,
            layout_inputs,
            layout_execution: None,
            editor_bounds: None,
            artwork: Artwork::new()?,
            render_budget,
            #[cfg(test)]
            render_threads: 0,
            #[cfg(test)]
            paint_profile: [0; 2],
            hits: Vec::new(),
            previous_hits: Vec::new(),
            input: Controls::default(),
            #[cfg(test)]
            input_publications: 0,
            pointer: (0.0, 0.0),
            prepared: None,
            panel: Rect {
                x: 0,
                y: 0,
                width: 0,
                height: 0,
            },
            bounds: Rect {
                x: 0,
                y: 0,
                width: 0,
                height: 0,
            },
            item_rows: 0,
            visible_listings: 0,
            listing_bar: None,
            visible_options: 0,
            editor,
            preview_time: None,
            scale: 1.0,
            animation: Damage::None,
            reveal: Default::default(),
            prediction_since: None,
            budget_fill: (0.0, false),
            time: current_time(),
            age_deadline: None,
        })
    }

    pub fn hit(&self, x: f64, y: f64) -> Option<Target> {
        self.input
            .hit((x as f32 / self.scale, y as f32 / self.scale))
            .map(|id| id.0)
    }

    pub fn move_pointer(&mut self, x: f64, y: f64) -> Option<Target> {
        self.pointer = (x, y);
        self.input
            .move_pointer((x as f32 / self.scale, y as f32 / self.scale))
            .map(|id| id.0)
    }

    pub fn pointer(&mut self, phase: PointerPhase, position: Option<(f64, f64)>) -> Option<Target> {
        if let Some(position) = position {
            self.pointer = position;
        }
        self.input
            .pointer(
                phase,
                (
                    self.pointer.0 as f32 / self.scale,
                    self.pointer.1 as f32 / self.scale,
                ),
            )
            .activated
            .map(|id| id.0)
    }

    pub fn cancel_pointer(&mut self) {
        self.input.cancel();
    }

    pub fn release_layers(&mut self) {
        self.composition.unmount();
        self.prepared = None;
        self.reveal = Default::default();
        self.layout_scene.borrow_mut().set_motion_enabled(false);
        self.presentation.reset();
        self.prediction_since = None;
    }

    pub fn reveal_deadline(&self) -> Option<std::time::Instant> {
        self.reveal
            .next
            .into_iter()
            .chain(self.layout_scene.borrow().next_deadline())
            .chain(self.presentation.next_deadline())
            .min()
    }

    pub fn field_rect(&self, target: Target) -> Option<Rect> {
        self.hits
            .iter()
            .find(|h| h.target == target)
            .map(|h| h.rect.inset(px(3, self.scale)))
    }

    pub fn target_damage(&self, target: Option<Target>) -> Damage {
        let Some(target) = target else {
            return Damage::None;
        };
        self.hits
            .iter()
            .filter(|hit| hit.target == target)
            .map(|hit| hit.rect)
            .reduce(Rect::union)
            .map(|rect| Damage::rect(rect.expanded(px(6, self.scale))))
            .unwrap_or(Damage::Full)
    }

    pub fn animation_damage(&self) -> Damage {
        self.animation.clone()
    }

    pub fn budget_damage(&self, fill: (f32, bool)) -> Damage {
        if fill == self.budget_fill {
            Damage::None
        } else {
            self.target_damage(Some(Target::RateBudget))
        }
    }

    pub fn time_damage(&mut self, now: u64) -> Damage {
        if self.preview_time.is_some() || now == self.time {
            return Damage::None;
        }
        let changed = now < self.time || self.age_deadline.is_some_and(|deadline| now >= deadline);
        self.time = now;
        if changed && self.age_deadline.is_some() {
            self.target_damage(Some(Target::Results))
        } else {
            Damage::None
        }
    }

    pub fn time_deadline(&self, now: std::time::Instant) -> Option<std::time::Instant> {
        self.age_deadline
            .filter(|_| self.preview_time.is_none())
            .map(|deadline| {
                let target = std::time::UNIX_EPOCH + std::time::Duration::from_secs(deadline);
                now + target
                    .duration_since(std::time::SystemTime::now())
                    .unwrap_or_default()
            })
    }

    pub fn maintenance_deadline(&self) -> Option<std::time::Instant> {
        self.composition.maintenance_deadline()
    }

    pub fn maintain(&self, now: std::time::Instant) {
        self.composition.maintain(now);
    }

    pub fn begin_edit(&mut self, target: Target, value: &str, select: bool) {
        self.editor.set_text(value, select);
        if let Some(rect) = self.field_rect(target) {
            self.editor
                .layout_scaled(rect, 12.0 * self.scale, self.scale);
        }
    }

    pub fn edit_click(&mut self, target: Target, x: f64, shift: bool) {
        if let Some(rect) = self.field_rect(target) {
            self.editor.click(x as f32 - rect.x as f32, shift);
        }
    }

    pub fn edit_drag(&mut self, target: Target, x: f64) {
        if let Some(rect) = self.field_rect(target) {
            self.editor.drag(x as f32 - rect.x as f32);
        }
    }

    pub fn next_field(
        &self,
        current: Option<Target>,
        backwards: bool,
        model: &EvaluateModel,
    ) -> Option<Target> {
        let fields: Vec<_> = self
            .hits
            .iter()
            .filter_map(|hit| match hit.target {
                Target::LevelMinimum | Target::LevelMaximum if model.level.enabled => {
                    Some(hit.target)
                }
                Target::Minimum(index) | Target::Maximum(index)
                    if model
                        .filters
                        .get(index)
                        .is_some_and(|filter| filter.enabled) =>
                {
                    Some(hit.target)
                }
                _ => None,
            })
            .collect();
        let index = fields.iter().position(|f| Some(*f) == current)?;
        let next = if backwards {
            index.checked_sub(1).unwrap_or(fields.len() - 1)
        } else {
            (index + 1) % fields.len()
        };
        fields.get(next).copied()
    }

    pub fn paint(
        &mut self,
        pixels: &mut [u8],
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
    ) -> Result<(), String> {
        let repair = Rect {
            x: 0,
            y: 0,
            width: render.size.0,
            height: render.size.1,
        };
        self.paint_region(pixels, render, model, interaction, repair)
    }

    pub fn paint_region(
        &mut self,
        pixels: &mut [u8],
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
        repair: impl Into<retinue_render::damage::Region>,
    ) -> Result<(), String> {
        self.prepare(render, model, interaction)?;
        self.paint_prepared(pixels, repair)
    }

    pub fn prepare(
        &mut self,
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
    ) -> Result<Damage, String> {
        match self.poll_prepare(render, model, interaction)? {
            std::task::Poll::Ready(damage) => Ok(damage),
            std::task::Poll::Pending => Err("Evaluate layout pending".into()),
        }
    }

    pub fn set_layout_execution(&mut self, execution: retinue_ui::runtime::LayoutExecution) {
        self.layout_execution = Some(execution);
    }

    pub fn poll_prepare(
        &mut self,
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
    ) -> Result<std::task::Poll<Damage>, String> {
        self.poll_prepare_at(render, model, interaction, None)
    }

    pub fn poll_prepare_at(
        &mut self,
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
        now: Option<std::time::Instant>,
    ) -> Result<std::task::Poll<Damage>, String> {
        #[cfg(test)]
        let profile_start = std::time::Instant::now();
        let Frame {
            size,
            scale,
            zoom,
            phase,
        } = render;
        let s = scale
            .min(size.0 as f32 / (MAIN + RAIL + 24.0))
            .min(size.1 as f32 / 640.0);
        let width = ((MAIN + RAIL) * s).round() as u32;
        let preferred = interaction
            .position
            .unwrap_or(((size.0.saturating_sub(width)) / 2, (32.0 * s) as u32));
        let origin = (
            preferred.0.min(size.0.saturating_sub(width)),
            preferred.1.min(size.1.saturating_sub((640.0 * s) as u32)),
        );
        let rows = self.rows(model, s);
        let two_titles = model
            .evaluation
            .as_ref()
            .is_some_and(|e| !e.item.name.is_empty() && e.item.name != e.item.base);
        let std::task::Poll::Ready(layout) = self.poll_layout(
            size,
            origin,
            s,
            &rows,
            interaction.item_scroll,
            two_titles,
            model,
            now,
        )?
        else {
            return Ok(std::task::Poll::Pending);
        };
        self.prepare_artwork(&layout, model, interaction, s)?;
        let previous_scale = self.scale;
        std::mem::swap(&mut self.hits, &mut self.previous_hits);
        self.hits.clear();
        self.listing_bar = None;
        self.animation = Damage::None;
        self.age_deadline = None;
        self.editor_bounds = None;
        self.scale = s;
        self.item_rows = rows.len();
        let mut p = Recording::new(size);
        let main = layout.visible_bounds(Node::Main);
        self.panel = main;
        self.bounds = layout.visible_bounds(Node::Root);
        p.section(Key::new("evaluate.backdrop", 0), main);
        fill(&mut p, main, rgba(0, 0, 0, 217));
        let bar = layout.bounds(Node::Bar);
        p.section(Key::new("evaluate.title", 0), bar);
        fill(&mut p, bar, rgba(22, 21, 18, 255));
        self.hits.push(Hit {
            target: Target::Drag,
            rect: bar,
        });
        for (target, x, icon) in [
            (Target::Trade, bar.x, Icon::Market),
            (
                Target::Menu(Menu::Settings),
                bar.x + bar.width - px(57, s),
                Icon::Settings,
            ),
            (Target::Close, bar.x + bar.width - px(28, s), Icon::Close),
        ] {
            let rect = Rect {
                x,
                y: bar.y,
                width: px(28, s),
                height: bar.height,
            };
            self.icon_button(&mut p, rect, target, icon, interaction, s);
        }
        let title_area = Rect {
            x: bar.x + px(28, s),
            width: bar.width.saturating_sub(px(85, s)),
            ..bar
        };
        let title_size = 12.0 * s;
        let prefix = "PoE2 - Evaluate ";
        let prefix_width = text_width(&self.ui, prefix, title_size).ceil() as u32;
        let league_text = elide(
            &self.ui,
            &format!(
                "({})",
                if model.league.is_empty() {
                    "League"
                } else {
                    &model.league
                }
            ),
            title_size,
            title_area.width.saturating_sub(prefix_width + px(8, s)),
        );
        let league_width = text_width(&self.ui, &league_text, title_size).ceil() as u32;
        let title_x =
            title_area.x + title_area.width.saturating_sub(prefix_width + league_width) / 2;
        p.draw_text_vertically_centered(
            &self.ui,
            TextLine::new(title_x, title_area.y, title_area.height),
            title_size,
            prefix,
            MUTED,
        );
        let league = Rect {
            x: title_x + prefix_width,
            width: league_width + px(4, s),
            ..title_area
        };
        self.hits.push(Hit {
            target: Target::Menu(Menu::League),
            rect: league,
        });
        p.draw_text_vertically_centered(
            &self.ui,
            TextLine::new(league.x, league.y, league.height),
            title_size,
            &league_text,
            if interaction.hover == Some(Target::Menu(Menu::League)) {
                INK
            } else {
                ACCENT
            },
        );
        fill(
            &mut p,
            Rect {
                x: bar.x + bar.width - px(29, s),
                y: bar.y + px(6, s),
                width: u(s),
                height: bar.height - px(12, s),
            },
            BORDER,
        );

        let card = layout.bounds(Node::Card);
        p.section(Key::new("evaluate.item-frame", 0), card);
        let header = layout.bounds(Node::Header);
        let body = Rect {
            y: header.y + header.height,
            height: card.height - header.height,
            ..card
        };
        surface(&mut p, body, px(4, s), rgba(35, 34, 29, 255), PANEL, u(s));
        fill(
            &mut p,
            Rect {
                height: px(4, s),
                ..body
            },
            rgba(35, 34, 29, 255),
        );
        fill(
            &mut p,
            Rect {
                x: body.x + u(s),
                width: body.width - 2 * u(s),
                height: px(4, s),
                ..body
            },
            PANEL,
        );
        let fallback = Item {
            name: "Item evaluation".into(),
            rarity: "Normal".into(),
            ..Item::default()
        };
        let item_data = model
            .evaluation
            .as_ref()
            .map(|e| &e.item)
            .unwrap_or(&fallback);
        let rarity = item_data.rarity.as_str();
        self.paint_item_header(&mut p, header, item_data, s);

        let item = layout.bounds(Node::Item);
        p.cached_section(Key::new("evaluate.item", 0), item, CacheHint::Stable);
        if rows
            .iter()
            .any(|r| r.modifier.is_some() || r.query.is_some())
        {
            let rail = Rect {
                x: main.x + main.width,
                y: item.y,
                width: px(128, s),
                height: card.y + card.height - item.y,
            };
            fill(&mut p, rail, PANEL);
            frame(&mut p, rail, rgba(35, 34, 29, 255), 1);
        }
        self.hits.push(Hit {
            target: Target::ItemScroll,
            rect: Rect {
                width: self.bounds.x + self.bounds.width - item.x,
                ..item
            },
        });
        let mut shown = 0;
        for (index, row) in rows.iter().enumerate().skip(interaction.item_scroll) {
            let Some(mut r) = layout.find_bounds(Node::Row(index)) else {
                break;
            };
            shown += 1;
            if row.separator {
                self.artwork.divider(
                    &mut p,
                    Rect {
                        y: r.y + u(s),
                        height: px(8, s),
                        ..r
                    },
                    rarity,
                    s,
                );
                r.y += px(ITEM_SEPARATOR, s);
                r.height = r.height.saturating_sub(px(ITEM_SEPARATOR, s));
            }
            let mut selected = false;
            if let Some(query) = row.query {
                let rail = Rect {
                    x: main.x + main.width + px(6, s),
                    y: r.y + (r.height.saturating_sub(px(20, s))) / 2,
                    width: px(116, s),
                    height: px(20, s),
                };
                match query {
                    Target::Menu(Menu::Rarity) => {
                        self.choice_button(&mut p, rail, Menu::Rarity, model, interaction, s);
                        selected = model.rarity.is_some();
                    }
                    Target::Level => {
                        self.hits.push(Hit {
                            target: Target::Level,
                            rect: r,
                        });
                        selected = model.level.enabled || interaction.hover == Some(Target::Level);
                        for (offset, target, value, hint) in [
                            (0, Target::LevelMinimum, &model.level.min, "Min"),
                            (1, Target::LevelMaximum, &model.level.max, "Max"),
                        ] {
                            let field = Rect {
                                x: rail.x + px(offset * 59, s),
                                width: px(56, s),
                                ..rail
                            };
                            self.numeric_field(
                                &mut p,
                                field,
                                target,
                                value,
                                hint,
                                model.level.enabled,
                                interaction,
                                s,
                            );
                        }
                    }
                    Target::Condition(index) => {
                        if model
                            .evaluation
                            .as_ref()
                            .and_then(|e| e.item.conditions.get(index))
                            .is_some_and(|c| c.id.is_some())
                        {
                            self.hits.push(Hit {
                                target: query,
                                rect: r,
                            });
                            selected = model.conditions.get(index).copied().unwrap_or(false)
                                || interaction.hover == Some(query);
                        }
                    }
                    _ => {}
                }
            }
            if let Some(mod_index) = row.modifier {
                let modifier = &model.evaluation.as_ref().unwrap().item.modifiers[mod_index];
                let filter = &model.filters[mod_index];
                if modifier.supported {
                    self.hits.push(Hit {
                        target: Target::Modifier(mod_index),
                        rect: r,
                    });
                    selected =
                        interaction.hover == Some(Target::Modifier(mod_index)) || filter.enabled;
                    let field_y = r.y + (r.height.saturating_sub(px(20, s))) / 2;
                    if modifier.min.is_some() {
                        self.hits.push(Hit {
                            target: Target::Include(mod_index),
                            rect: Rect {
                                x: main.x + main.width + px(6, s),
                                y: field_y,
                                width: px(115, s),
                                height: px(20, s),
                            },
                        });
                    }
                    for (offset, target, value, hint) in [
                        (0, Target::Minimum(mod_index), filter.min.as_str(), "Min"),
                        (1, Target::Maximum(mod_index), filter.max.as_str(), "Max"),
                    ]
                    .into_iter()
                    .filter(|_| modifier.min.is_some())
                    {
                        let field = Rect {
                            x: main.x + main.width + px(6 + offset * 59, s),
                            y: field_y,
                            width: px(56, s),
                            height: px(20, s),
                        };
                        self.numeric_field(
                            &mut p,
                            field,
                            target,
                            value,
                            hint,
                            filter.enabled,
                            interaction,
                            s,
                        );
                    }
                } else {
                    self.hits.push(Hit {
                        target: Target::ReadOnlyModifier(mod_index),
                        rect: r,
                    });
                }
            }
            self.paint_item_row(&mut p, r, row, rarity, selected, s);
        }
        if interaction.item_scroll > 0 || shown < rows.len() {
            let track = Rect {
                x: item.x + item.width - px(3, s),
                y: item.y,
                width: px(2, s),
                height: item.height,
            };
            fill(&mut p, track, BORDER);
            let height = track.height * shown.max(1) as u32 / rows.len().max(1) as u32;
            fill(
                &mut p,
                Rect {
                    y: track.y
                        + (track.height - height) * interaction.item_scroll as u32
                            / rows.len().saturating_sub(shown).max(1) as u32,
                    height,
                    ..track
                },
                MUTED,
            );
        }
        let profiles = layout.bounds(Node::Profiles);
        p.section(Key::new("evaluate.profiles", 0), profiles);
        self.artwork.divider(
            &mut p,
            Rect {
                y: profiles.y + u(s),
                height: px(8, s),
                ..profiles
            },
            rarity,
            s,
        );
        let segments = &item_data.profiles;
        let widths: Vec<_> = segments
            .iter()
            .map(|profile| {
                text_width(&self.ui, profile.label(), 14.0 * s).ceil() as u32 + px(24, s)
            })
            .collect();
        // Each reference label has a -11px leading and 24px trailing margin.
        let mut x = (profiles.x
            + profiles
                .width
                .saturating_sub(widths.iter().sum::<u32>() + px(13 * segments.len() as u32, s))
                / 2)
        .saturating_sub(px(11, s));
        for (&profile, width) in segments.iter().zip(widths) {
            let target = Target::Profile(profile);
            let label = profile.label();
            let rect = Rect {
                x,
                y: profiles.y + px(ITEM_SEPARATOR, s),
                height: px(24, s),
                width,
                ..profiles
            };
            x += width + px(13, s);
            self.hits.push(Hit { target, rect });
            let selected = model.profile == Some(profile);
            self.artwork.profile_radio(
                &mut p,
                Rect {
                    x: rect.x + px(4, s),
                    y: rect.y + px(4, s),
                    width: px(16, s),
                    height: px(16, s),
                },
                selected,
            );
            p.draw_text_vertically_centered(
                &self.ui,
                TextLine::new(rect.x + px(24, s), rect.y, rect.height),
                14.0 * s,
                label,
                MUTED,
            );
        }
        for x in [body.x, body.x + body.width - u(s)] {
            fill(
                &mut p,
                Rect {
                    x,
                    width: u(s),
                    height: body.height - px(4, s),
                    ..body
                },
                rgba(35, 34, 29, 255),
            );
        }
        let prediction_phase = match (model.predicting, now) {
            (true, Some(now)) => {
                let start = *self.prediction_since.get_or_insert(now);
                reveal::pulse(now.saturating_duration_since(start))
            }
            _ => {
                self.prediction_since = None;
                phase
            }
        };
        if let Some(rect) = layout.find_bounds(Node::Estimate) {
            p.section(Key::new("evaluate.estimate", 0), rect);
            self.paint_estimate(&mut p, rect, model, s, prediction_phase);
            if model.predicting {
                self.animation = self.animation.clone().union(Damage::rect(rect));
            }
        }
        p.section(Key::new("evaluate.search", 0), layout.bounds(Node::Content));
        self.paint_search_accessories(&mut p, &layout, model, s);
        self.paint_trade_disclosure(&mut p, &layout, model, interaction, s, phase);
        p.section(Key::new("evaluate.popups", 0), self.bounds);
        if interaction.tooltip && interaction.menu.is_none() {
            self.paint_listing_preview(&mut p, &layout, model, interaction, size, s);
        }
        self.paint_menu(&mut p, model, interaction, bar, size, s, zoom);
        if interaction.tooltip {
            if let Some(target) = interaction.hover {
                let hint = match target {
                    Target::ScaleDown => Some("Zoom out"),
                    Target::ScaleUp => Some("Zoom in"),
                    Target::Close => Some("Close (Escape)"),
                    Target::Trade | Target::TradeLink => Some("Open trade search in browser"),
                    Target::ReadOnlyModifier(index) => {
                        Some(match item_data.modifiers[index].resolution.as_deref() {
                            Some("ambiguous") => "This modifier has conflicting trade mappings",
                            Some("unsupported_filter") => {
                                "This modifier needs an unsupported filter type"
                            }
                            _ => "No matching trade filter for this modifier",
                        })
                    }
                    Target::EstimateInfo => Some(
                        "Based on recent similar trades. Higher reliability with more consistent market data.",
                    ),
                    Target::EstimateAmount => {
                        Some("Estimated asking price; not a guaranteed sale price")
                    }
                    Target::RateBudget => Some(if self.budget_fill.1 {
                        "Trade requests are cooling down. Wait before searching again."
                    } else {
                        "Trade request usage. A full bar requires a short cooldown."
                    }),
                    Target::ListingCurrency(index) => model
                        .results
                        .as_ref()
                        .and_then(|r| r.listings.get(index))
                        .map(|row| {
                            self.currencies
                                .get(&row.currency)
                                .map_or(row.currency.as_str(), |icon| icon.source.text.as_str())
                        }),
                    Target::TradeMethod(index) => model
                        .results
                        .as_ref()
                        .and_then(|r| r.listings.get(index))
                        .and_then(|row| match row.trade_type.as_str() {
                            "secure" => Some("Instant Buyout"),
                            "whisper" => Some("In Person Trade"),
                            _ => None,
                        }),
                    Target::Menu(Menu::Settings) => Some("Settings"),
                    Target::Profile(Profile::Base) => {
                        Some("Match base, item level and fixed modifiers")
                    }
                    Target::Profile(Profile::Quick) => Some(
                        if item_data.ranking_status.as_deref() == Some("unavailable") {
                            "Ranking unavailable; select modifiers manually"
                        } else {
                            "Include the highest-ranked modifier groups"
                        },
                    ),
                    Target::Profile(Profile::Exact) => Some("Include all supported modifiers"),
                    Target::Profile(Profile::Broad) => {
                        Some("Reduce selected minimum bounds by 10%")
                    }
                    _ => None,
                };
                if let (Some(hint), Some(hit)) =
                    (hint, self.hits.iter().find(|h| h.target == target))
                {
                    let width = (text_width(&self.ui, hint, 12.0 * s).ceil() as u32 + px(16, s))
                        .min(self.bounds.width);
                    let rect = Rect {
                        x: hit.rect.x.min(self.bounds.x + self.bounds.width - width),
                        y: hit.rect.y + hit.rect.height + px(3, s),
                        width,
                        height: px(26, s),
                    };
                    fill(&mut p, rect, PANEL);
                    frame(&mut p, rect, BORDER, 1);
                    self.label(&mut p, rect, hint, 12.0 * s, INK, false);
                }
            }
        }
        let clip = now.and_then(|now| {
            let stage = (
                model.evaluation.is_some(),
                model.predicting || model.estimate.is_some(),
                model.error.is_some(),
            );
            let height = self.reveal.sample(main.height, size, s, stage, now);
            if height >= main.height {
                return None;
            }
            self.panel.height = height;
            self.bounds.height = height;
            let clip = Rect {
                width: size.0,
                height: main.y + height,
                ..Rect::default()
            };
            self.hits.retain_mut(|hit| {
                hit.rect = hit.rect.intersection(clip);
                hit.rect.height != 0 && hit.rect.width != 0
            });
            Some(clip)
        });
        if self.hits != self.previous_hits || s != previous_scale {
            self.publish_hits(s);
        }
        let drawing = p.finish().with_clip(clip);
        #[cfg(test)]
        {
            self.paint_profile[0] += profile_start.elapsed().as_nanos() as u64;
        }
        let damage = self.composition.update(drawing, render.size)?;
        self.prepared = Some(render);
        Ok(std::task::Poll::Ready(damage))
    }

    fn publish_hits(&mut self, s: f32) {
        #[cfg(test)]
        {
            self.input_publications += 1;
        }
        let mut occurrences = std::collections::HashMap::new();
        self.input.update(self.hits.iter().map(|hit| {
            let occurrence = occurrences.entry(hit.target).or_insert(0);
            let key = (hit.target, *occurrence);
            *occurrence += 1;
            let mut region = ControlRegion::new(
                key,
                retinue_ui::Bounds::new(
                    hit.rect.x as f32 / s,
                    hit.rect.y as f32 / s,
                    hit.rect.width as f32 / s,
                    hit.rect.height as f32 / s,
                ),
            );
            region.input.activation = Activation::Press;
            region
        }));
    }

    pub fn paint_scene(&self) -> Option<retinue_render::surface::Snapshot> {
        self.prepared.as_ref()?;
        Some(
            self.composition
                .snapshot(retinue_render::Color::rgba(0, 0, 0, 0)),
        )
    }

    pub fn paint_prepared(
        &mut self,
        pixels: &mut [u8],
        repair: impl Into<retinue_render::damage::Region>,
    ) -> Result<(), String> {
        let size = self
            .prepared
            .as_ref()
            .ok_or("Evaluate frame was not prepared")?
            .size;
        let repair = repair.into();
        let _pass = self.composition.render_host().begin_pass(0);
        self.prepare_rasters(&repair);
        let render_frame = self.begin_frame();
        let mut painter = Painter::with_threads(pixels, size.0, size.1, render_frame.threads())
            .map_err(|e| e.to_string())?;
        #[cfg(test)]
        {
            self.render_threads = painter.thread_count();
        }
        painter.repair(&repair);
        self.draw_prepared(&mut painter, &repair)?;
        #[cfg(test)]
        let submitted = std::time::Instant::now();
        let result = painter.finish().map_err(|e| e.to_string());
        #[cfg(test)]
        {
            self.paint_profile[1] += submitted.elapsed().as_nanos() as u64;
        }
        result
    }

    pub fn begin_frame(&self) -> retinue_render::RenderPass {
        self.composition.begin_frame(self.render_budget)
    }

    pub fn render_host(&self) -> retinue_render::RenderHost {
        self.composition.render_host()
    }

    pub fn render_threads(&self) -> std::num::NonZeroU32 {
        self.render_budget
    }

    pub fn prepare_rasters(&mut self, repair: &retinue_render::damage::Region) {
        self.composition.prepare_rasters(repair);
    }

    pub fn prepare_packet(
        &mut self,
        repair: &retinue_render::damage::Region,
        wake: retinue_render::Wake,
    ) -> Result<retinue_render::PacketJob, String> {
        self.prepared
            .take()
            .ok_or("Evaluate frame was not prepared")?;
        self.composition.prepare_packet(repair, wake)
    }

    pub fn prepared(&mut self) {
        if self.composition.has_deferred() {
            self.animation = std::mem::take(&mut self.animation).union(Damage::rect(self.bounds));
        }
    }

    pub fn draw_prepared(
        &mut self,
        painter: &mut Painter<'_>,
        repair: &retinue_render::damage::Region,
    ) -> Result<(), String> {
        #[cfg(test)]
        {
            self.render_threads = painter.thread_count();
        }
        let render = self
            .prepared
            .take()
            .ok_or("Evaluate frame was not prepared")?;
        if render.size != (painter.width(), painter.height()) {
            return Err("Evaluate target size mismatch".into());
        }
        painter.clear();
        self.composition
            .draw_prepared(painter, repair.bounds(), |_, _| {
                unreachable!("Evaluate ink is recorded")
            });
        if self.composition.has_deferred() {
            self.animation = std::mem::take(&mut self.animation).union(Damage::rect(self.bounds));
        }
        Ok(())
    }

    fn paint_search_accessories(
        &mut self,
        p: &mut Canvas,
        layout: &Layout,
        model: &EvaluateModel,
        s: f32,
    ) {
        self.budget_fill = model.budget.fill(std::time::Instant::now());
        if let Some(rect) = layout.find_bounds(Node::RateBudget) {
            p.fill_rounded_rect(
                rect.x,
                rect.y,
                rect.width,
                rect.height,
                px(3, s),
                rgba(11, 11, 11, 255),
            );
            let width = (rect.width as f32 * self.budget_fill.0).round() as u32;
            if width > 0 {
                let x = if self.budget_fill.1 {
                    rect.x + rect.width - width
                } else {
                    rect.x
                };
                p.fill_rounded_rect(
                    x,
                    rect.y,
                    width,
                    rect.height,
                    px(3, s),
                    rgba(118, 109, 78, 255),
                );
            }
            self.hits.push(Hit {
                target: Target::RateBudget,
                rect,
            });
        }
        if let Some(rect) = layout.find_bounds(Node::Error) {
            self.paint_error(p, rect, model.error.as_deref().unwrap_or_default(), s);
        }
        if let Some(footer) = layout.find_bounds(Node::Footer) {
            self.paint_unlisted_footer(p, footer, s);
        }
    }

    fn paint_trade_disclosure(
        &mut self,
        p: &mut Recording,
        layout: &Layout,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
        phase: f32,
    ) {
        for &node in &layout.0 {
            let ink = if node.key == Node::SearchBranch.into() {
                Key::new("evaluate.search-button", 0)
            } else if node.key == Node::ResultsBranch.into() {
                Key::new("evaluate.results", 0)
            } else {
                continue;
            };
            p.presented_section(ink, node, 1., |p, _, clip| {
                let first_hit = self.hits.len();
                self.paint_search(p, layout, model, interaction, s, phase);
                self.hits
                    .extract_if(first_hit.., |hit| {
                        hit.rect = hit.rect.intersection(clip);
                        hit.rect.is_empty()
                    })
                    .for_each(drop);
            });
        }
    }

    fn paint_search(
        &mut self,
        p: &mut Canvas,
        layout: &Layout,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
        phase: f32,
    ) {
        let cooldown = model.retry_after();
        let unavailable = model
            .evaluation
            .as_ref()
            .is_some_and(|e| e.item.trade_unavailable.is_some());
        if let Some(search) = layout.find_bounds(Node::Search) {
            let hovered =
                !unavailable && cooldown == 0 && interaction.hover == Some(Target::Search);
            let highlighted = hovered || model.loading;
            let background = if highlighted {
                rgba(35, 34, 29, 255)
            } else {
                rgba(22, 21, 18, 255)
            };
            let disabled = unavailable || cooldown > 0;
            let border = if model.loading {
                ACCENT
            } else if disabled {
                rgba(50, 49, 46, 255)
            } else {
                rgba(118, 109, 78, 255)
            };
            let mut inner_border = if model.loading {
                ACCENT
            } else {
                rgba(118, 109, 78, 255)
            };
            inner_border[3] = 102;
            for (rect, radius, color) in [
                (search, 4, border),
                (search.inset(u(s)), 3, background),
                (search.inset(px(5, s)), 2, inner_border),
                (search.inset(px(6, s)), 1, background),
            ] {
                p.fill_rounded_rect(
                    rect.x,
                    rect.y,
                    rect.width,
                    rect.height,
                    px(radius, s),
                    color,
                );
            }
            let ornaments = search_ornament_rects(
                search,
                s,
                if model.loading {
                    6
                } else if hovered {
                    14
                } else {
                    10
                },
            );
            self.artwork.search_ornaments(p, ornaments, highlighted);
            if !model.loading && !unavailable && cooldown == 0 {
                self.hits
                    .extend(std::iter::once(search).chain(ornaments).map(|rect| Hit {
                        target: Target::Search,
                        rect,
                    }));
            }
            let label = if model.loading {
                if model.evaluation.is_some() {
                    "Searching...".into()
                } else {
                    "Reading item...".into()
                }
            } else if model.evaluation.is_none() {
                "Retry".into()
            } else if cooldown > 0 {
                format!("Search {cooldown}s")
            } else {
                "Search".into()
            };
            let text_width = text_width(&self.ui_bold, &label, 14.0 * s).ceil() as u32;
            p.draw_text_vertically_centered(
                &self.ui_bold,
                TextLine::new(
                    search.x + search.width.saturating_sub(text_width) / 2,
                    search.y,
                    search.height.saturating_sub(u(s)),
                ),
                14.0 * s,
                &label,
                if disabled {
                    rgba(255, 255, 255, 77)
                } else {
                    ACCENT
                },
            );
            if model.loading {
                self.animation = self.animation.clone().union(Damage::rect(search));
                fill(
                    p,
                    Rect {
                        x: search.x
                            + ((search.width.saturating_sub(px(64, s))) as f32 * phase) as u32,
                        y: search.y + search.height - u(s),
                        width: px(64, s),
                        height: u(s),
                    },
                    ACCENT,
                );
            }
        }
        if let Some(results) = &model.results {
            let status = layout.bounds(Node::Status);
            let inner = Rect {
                x: status.x + px(16, s),
                width: status.width.saturating_sub(px(32, s)),
                ..status
            };
            p.draw_text_vertically_centered(
                &self.ui,
                TextLine::new(inner.x, inner.y, inner.height),
                12.0 * s,
                &format!("{}/{}", results.listings.len(), results.returned),
                rgba(115, 113, 94, 255),
            );
            if model.loading || model.fetching || model.fetch_error.is_some() || model.results_stale
            {
                let message = if model.results_stale && (model.loading || model.fetching) {
                    "Updating results...".to_owned()
                } else if model.loading {
                    "Searching...".to_owned()
                } else if model.fetching {
                    "Fetching...".to_owned()
                } else if model.results_stale && model.fetch_error.is_none() {
                    "Showing previous results".to_owned()
                } else if model.results_stale {
                    "Unable to update results".to_owned()
                } else if cooldown > 0 {
                    format!("Unable to fetch data ({cooldown}s)")
                } else {
                    "Unable to fetch data".to_owned()
                };
                self.label(
                    p,
                    inner,
                    &message,
                    12.0 * s,
                    if model.fetch_error.is_some() {
                        rgba(232, 13, 13, 255)
                    } else {
                        rgba(115, 113, 94, 255)
                    },
                    false,
                );
            } else {
                let prefix = "Results from ";
                let url = "pathofexile.com/trade";
                let prefix_width = text_width(&self.ui, prefix, 12.0 * s).round() as u32;
                let link_width = text_width(&self.ui, url, 12.0 * s).round() as u32;
                let start = inner.x + inner.width.saturating_sub(prefix_width + link_width) / 2;
                let link = Rect {
                    x: start + prefix_width,
                    y: status.y,
                    width: link_width,
                    height: status.height,
                };
                self.hits.push(Hit {
                    target: Target::TradeLink,
                    rect: link,
                });
                p.draw_text_vertically_centered(
                    &self.ui,
                    TextLine::new(start, status.y, status.height),
                    12.0 * s,
                    prefix,
                    rgba(115, 113, 94, 255),
                );
                let color = if interaction.hover == Some(Target::TradeLink) {
                    INK
                } else {
                    ACCENT
                };
                p.draw_text_vertically_centered(
                    &self.ui,
                    TextLine::new(link.x, link.y, link.height),
                    12.0 * s,
                    url,
                    color,
                );
                let underline = (status.y + status.height / 2 + px(6, s)) as f64;
                p.draw_line(
                    (link.x as f64, underline),
                    ((link.x + link.width) as f64, underline),
                    s as f64,
                    color,
                );
            }
            let refresh = Rect {
                x: inner.x + inner.width - px(16, s),
                y: status.y + status.height.saturating_sub(px(16, s)) / 2,
                width: px(16, s),
                height: px(16, s),
            };
            if cooldown == 0 && !model.fetching && !model.loading {
                self.icon_button(p, refresh, Target::Search, Icon::Refresh, interaction, s);
            } else {
                self.artwork.icon(p, refresh, "refresh", false);
            }
            let filters = layout.bounds(Node::ResultFilters);
            for (i, menu) in [Menu::Currency, Menu::Status, Menu::Indexed]
                .into_iter()
                .enumerate()
            {
                let rect = Rect {
                    x: filters.x + px(i as u32 * 136, s),
                    width: px(128, s),
                    height: px(32, s),
                    ..filters
                };
                self.choice_button(p, rect, menu, model, interaction, s);
            }
            self.paint_results(p, layout, model, interaction, s);
        }
    }

    fn paint_unlisted_footer(&self, p: &mut Canvas, footer: Rect, s: f32) {
        let message = "Not listed in the trade catalog";
        for (i, line) in wrap(&self.ui, message, 12.0 * s, footer.width - px(8, s))
            .iter()
            .take(2)
            .enumerate()
        {
            self.label(
                p,
                Rect {
                    y: footer.y + i as u32 * px(18, s),
                    height: px(18, s),
                    ..footer
                },
                line,
                12.0 * s,
                MUTED,
                false,
            );
        }
    }

    fn choice_button(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        menu: Menu,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
    ) {
        self.hits.push(Hit {
            target: Target::Menu(menu),
            rect,
        });
        surface(
            p,
            rect,
            px(4, s),
            BORDER,
            if interaction.hover == Some(Target::Menu(menu)) {
                rgba(37, 36, 30, 255)
            } else {
                rgba(22, 21, 18, 255)
            },
            u(s),
        );
        self.label(
            p,
            Rect {
                width: rect.width.saturating_sub(px(18, s)),
                ..rect
            },
            model.choice_label(menu.key()),
            if rect.height >= px(28, s) {
                14.0 * s
            } else {
                12.0 * s
            },
            MUTED,
            true,
        );
        let x = (rect.x + rect.width - px(10, s)) as f64;
        let y = (rect.y + rect.height / 2) as f64;
        p.draw_line(
            (x - 3.0 * s as f64, y - 1.0),
            (x, y + 2.0 * s as f64),
            s as f64,
            MUTED,
        );
        p.draw_line(
            (x, y + 2.0 * s as f64),
            (x + 3.0 * s as f64, y - 1.0),
            s as f64,
            MUTED,
        );
    }

    fn paint_menu(
        &mut self,
        p: &mut Canvas,
        model: &EvaluateModel,
        interaction: &Interaction,
        bar: Rect,
        size: (u32, u32),
        s: f32,
        zoom: f32,
    ) {
        let Some(menu) = interaction.menu else { return };
        let anchor = self
            .hits
            .iter()
            .find(|h| h.target == Target::Menu(menu))
            .map(|h| h.rect)
            .or(interaction.menu_anchor)
            .unwrap_or(bar);
        let width = if menu == Menu::Settings {
            px(280, s)
        } else {
            menu.choices(model)
                .map(|(_, text)| text_width(&self.ui, text, 12.0 * s).ceil() as u32 + px(28, s))
                .max()
                .unwrap_or(0)
                .max(anchor.width)
                .min(px(360, s))
        }
        .min(size.0);
        let rows = if menu == Menu::Settings {
            6
        } else {
            menu.choices(model).count()
        };
        let height = px(rows as u32 * 30 + 8, s).min(size.1);
        let rect = Rect {
            x: anchor.x.min(size.0.saturating_sub(width)),
            y: (anchor.y + anchor.height).min(size.1.saturating_sub(height)),
            width,
            height,
        };
        fill(p, rect, PANEL);
        frame(p, rect, BORDER, u(s));
        self.shield_popup();
        self.hits.push(Hit {
            target: Target::Popup,
            rect,
        });
        let x = self.bounds.x.min(rect.x);
        let y = self.bounds.y.min(rect.y);
        self.bounds = Rect {
            x,
            y,
            width: (rect.x + rect.width).max(self.bounds.x + self.bounds.width) - x,
            height: (rect.y + rect.height).max(self.bounds.y + self.bounds.height) - y,
        };
        if menu == Menu::Settings {
            let row = Rect {
                x: rect.x + px(6, s),
                y: rect.y + px(4, s),
                width: rect.width - px(12, s),
                height: px(30, s),
            };
            self.label(p, cell(row, 0.0, 0.45), "UI scale", 12.0 * s, INK, true);
            self.icon_button(
                p,
                cell(row, 0.48, 0.62),
                Target::ScaleDown,
                Icon::Minus,
                interaction,
                s,
            );
            self.label(
                p,
                cell(row, 0.62, 0.84),
                &format!("{}%", (zoom * 100.0).round()),
                12.0 * s,
                INK,
                false,
            );
            self.icon_button(
                p,
                cell(row, 0.84, 1.0),
                Target::ScaleUp,
                Icon::Plus,
                interaction,
                s,
            );
            for (i, sub) in [Menu::Status, Menu::Currency, Menu::Indexed]
                .into_iter()
                .enumerate()
            {
                self.choice_button(
                    p,
                    Rect {
                        y: row.y + px((i as u32 + 1) * 30, s),
                        ..row
                    },
                    sub,
                    model,
                    interaction,
                    s,
                );
            }
            self.button(
                p,
                Rect {
                    y: row.y + px(120, s),
                    ..row
                },
                Target::Base,
                if model.base {
                    "Match item base: on"
                } else {
                    "Match item base: off"
                },
                interaction,
                s,
            );
            self.button(
                p,
                Rect {
                    y: row.y + px(150, s),
                    ..row
                },
                Target::Clear,
                "Clear selected modifiers",
                interaction,
                s,
            );
        } else {
            self.visible_options = ((rect.height.saturating_sub(px(8, s)) as f32 / (30.0 * s))
                + 0.01)
                .floor()
                .max(1.0) as usize;
            let start = interaction.menu_scroll.min(
                menu.choices(model)
                    .count()
                    .saturating_sub(self.visible_options),
            );
            for (offset, (i, (_, text))) in menu
                .choices(model)
                .enumerate()
                .skip(start)
                .take(self.visible_options)
                .enumerate()
            {
                let row = Rect {
                    x: rect.x + px(4, s),
                    y: rect.y + px(4 + offset as u32 * 30, s),
                    width: rect.width - px(8, s),
                    height: px(4 + (offset as u32 + 1) * 30, s) - px(4 + offset as u32 * 30, s),
                };
                let selected = text == model.choice_label(menu.key());
                let target = Target::Option(menu, i);
                self.hits.push(Hit { target, rect: row });
                if selected || interaction.hover == Some(target) {
                    fill(p, row, rgba(37, 36, 30, 255));
                }
                self.label(
                    p,
                    row,
                    text,
                    12.0 * s,
                    if selected { INK } else { MUTED },
                    true,
                );
                if selected {
                    fill(
                        p,
                        Rect {
                            width: px(2, s),
                            ..row
                        },
                        ACCENT,
                    );
                }
            }
        }
    }

    fn numeric_field(
        &mut self,
        p: &mut Canvas,
        field: Rect,
        target: Target,
        value: &str,
        hint: &str,
        enabled: bool,
        interaction: &Interaction,
        s: f32,
    ) {
        self.hits.push(Hit {
            target,
            rect: field,
        });
        surface(
            p,
            field,
            px(4, s),
            if interaction.focus == Some(target) {
                ACCENT
            } else {
                BORDER
            },
            if enabled {
                rgba(22, 21, 18, 255)
            } else {
                rgba(45, 44, 40, 255)
            },
            u(s),
        );
        if interaction.focus == Some(target) {
            let bounds = field.inset(px(3, s));
            self.editor_bounds = Some(bounds);
            p.editor(
                &mut self.editor,
                bounds,
                12.0 * s,
                Colors {
                    text: INK,
                    selection: rgba(70, 63, 43, 255),
                },
            );
        } else {
            self.label(
                p,
                field,
                if value.is_empty() { hint } else { value },
                12.0 * s,
                if enabled { INK } else { MUTED },
                !value.is_empty(),
            );
        }
    }

    fn rows(&mut self, model: &EvaluateModel, s: f32) -> Rc<[Row]> {
        let Some(e) = &model.evaluation else {
            self.wrapped = None;
            return Rc::default();
        };
        if let Some(wrapped) = &self.wrapped
            && wrapped.source.as_ptr() == std::sync::Arc::as_ptr(e)
            && wrapped.scale == s
        {
            return wrapped.rows.clone();
        }
        let rows: Rc<[Row]> = self.rows_for_item(&e.item, s).into();
        self.wrapped = Some(WrappedRows {
            source: std::sync::Arc::downgrade(e),
            scale: s,
            rows: rows.clone(),
        });
        rows
    }

    fn rows_for_item(&self, item: &Item, s: f32) -> Vec<Row> {
        let mut rows = Vec::new();
        if matches!(item.rarity.as_str(), "Normal" | "Magic" | "Rare") {
            rows.push(Row {
                lines: vec![format!("Item Rarity: {}", item.rarity)],
                modifier: None,
                separator: false,
                query: Some(Target::Menu(Menu::Rarity)),
            });
        }
        if let Some(level) = item.item_level {
            rows.push(Row {
                lines: vec![format!("Item Level: {level}")],
                modifier: None,
                separator: false,
                query: Some(Target::Level),
            });
        }
        for property in &item.properties {
            rows.push(Row {
                lines: wrap(
                    &self.item,
                    &property.text,
                    ITEM_TEXT_SIZE * s,
                    ((CONTENT - 32.0) * s) as u32,
                ),
                modifier: None,
                separator: false,
                query: None,
            });
        }
        for (i, m) in item.modifiers.iter().enumerate() {
            rows.push(Row {
                lines: wrap(
                    &self.item,
                    &m.text,
                    ITEM_TEXT_SIZE * s,
                    ((CONTENT - 32.0) * s) as u32,
                ),
                modifier: Some(i),
                separator: false,
                query: None,
            });
        }
        if item.rarity == "Gem" {
            rows.sort_by_key(|row| row.modifier.is_none());
        }
        for index in 1..rows.len() {
            let group = |row: &Row| {
                (
                    row.modifier.map(|i| item.modifiers[i].section.as_str()),
                    row.query.is_some(),
                )
            };
            rows[index].separator = group(&rows[index]) != group(&rows[index - 1]);
        }
        for (index, condition) in item.conditions.iter().enumerate() {
            rows.push(Row {
                lines: vec![condition.text.clone()],
                modifier: None,
                separator: index == 0,
                query: Some(Target::Condition(index)),
            });
        }
        rows
    }
    #[cfg(test)]
    fn layout(
        &self,
        size: (u32, u32),
        origin: (u32, u32),
        scale: f32,
        rows: &[Row],
        scroll: usize,
        two_titles: bool,
        model: &EvaluateModel,
    ) -> Result<Layout, String> {
        match self.poll_layout(size, origin, scale, rows, scroll, two_titles, model, None)? {
            std::task::Poll::Ready(layout) => Ok(layout),
            std::task::Poll::Pending => Err("Evaluate layout pending".into()),
        }
    }

    fn poll_layout(
        &self,
        size: (u32, u32),
        origin: (u32, u32),
        s: f32,
        rows: &[Row],
        scroll: usize,
        two_titles: bool,
        model: &EvaluateModel,
        now: Option<std::time::Instant>,
    ) -> Result<std::task::Poll<Layout>, String> {
        let header_height = if two_titles { 54.0 } else { 34.0 };
        let results = model.results.is_some();
        let error_height = model
            .error
            .as_ref()
            .map(|message| {
                36.0 + 17.0
                    * wrap(&self.ui, message, 14.0 * s, px(CONTENT as u32 - 52, s))
                        .len()
                        .max(1) as f32
            })
            .unwrap_or(0.0);
        let estimate_height = plaques::estimate_height(model);
        let extra = if model.budget.visible() { 11.0 } else { 0.0 }
            + if estimate_height > 0.0 {
                estimate_height + 8.0
            } else {
                0.0
            }
            + if error_height > 0.0 {
                error_height + 8.0
            } else {
                0.0
            };
        let intrinsic = rows.iter().map(|r| r.height() * s).sum::<f32>() + 6.0 * s;
        let viewport = [56.0, 388.0].map(|reserved| {
            let available =
                size.1 as f32 - origin.1 as f32 - (96.0 + extra + reserved + header_height) * s;
            intrinsic
                .min(available.clamp(90.0 * s, 390.0 * s))
                .max(38.0 * s)
        });
        let mut used = 0.0;
        let mut visible = Vec::new();
        for (index, row) in rows.iter().enumerate().skip(scroll) {
            let height = row.height() * s;
            if used + height > viewport[0] - 6.0 * s {
                break;
            }
            visible.push((index, height));
            used += height;
        }
        let mut tree = self.layout_scene.borrow_mut();
        let enabled =
            now.is_some() && model.evaluation.is_some() && self.reveal.has_item_on(size, s);
        tree.set_motion_enabled(enabled);
        EvaluateView {
            scale: s,
            origin,
            rows: visible,
            viewport,
            header: header_height * s,
            estimate: estimate_height * s,
            error: error_height * s,
            expanded: results,
            budget: model.budget.visible(),
            unlisted: model
                .evaluation
                .as_ref()
                .is_some_and(|e| e.item.trade_unavailable.is_some()),
        }
        .publish(&self.layout_inputs);
        let progress = tree
            .advance_at(
                size,
                1.0,
                now.map_or_else(retinue_ui::timeline::FrameTime::now, |instant| {
                    retinue_ui::timeline::FrameTime::now().at(instant)
                }),
                self.layout_execution.as_ref(),
            )?
            .completion?;
        if progress.is_pending() {
            return Ok(std::task::Poll::Pending);
        }
        Ok(std::task::Poll::Ready(Layout(
            self.presentation.project(
                &tree,
                now.unwrap_or_else(std::time::Instant::now),
                enabled,
            )?,
            size,
        )))
    }
    fn button(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        target: Target,
        text: &str,
        i: &Interaction,
        s: f32,
    ) {
        self.hits.push(Hit { target, rect });
        let rect = rect.inset(px(2, s));
        p.fill_rounded_rect(rect.x, rect.y, rect.width, rect.height, px(2, s), BORDER);
        let inside = rect.inset(u(s));
        p.fill_rounded_rect(
            inside.x,
            inside.y,
            inside.width,
            inside.height,
            u(s),
            if i.hover == Some(target) {
                rgba(59, 55, 43, 255)
            } else {
                rgba(33, 31, 25, 255)
            },
        );
        self.label(p, rect, text, 12.0 * s, INK, false);
    }
    fn icon_button(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        target: Target,
        icon: Icon,
        i: &Interaction,
        s: f32,
    ) {
        self.hits.push(Hit { target, rect });
        if i.hover == Some(target) {
            fill(
                p,
                rect,
                match icon {
                    Icon::Close => rgba(239, 67, 67, 255),
                    Icon::Market | Icon::Settings => rgba(22, 21, 18, 255),
                    _ => rgba(59, 55, 43, 255),
                },
            );
        }
        let (x, y) = (
            rect.x as f64 + rect.width as f64 / 2.0,
            rect.y as f64 + rect.height as f64 / 2.0,
        );
        let r = 4.0 * s as f64;
        match icon {
            Icon::Close | Icon::Market | Icon::Settings | Icon::Refresh => {
                let name = match icon {
                    Icon::Close => "close",
                    Icon::Market => "market",
                    Icon::Refresh => "refresh",
                    _ => "settings",
                };
                let side = px(16, s);
                self.artwork.icon(
                    p,
                    Rect {
                        x: rect.x + (rect.width - side) / 2,
                        y: rect.y + (rect.height - side) / 2,
                        width: side,
                        height: side,
                    },
                    name,
                    i.hover == Some(target),
                );
            }
            Icon::Minus | Icon::Plus => {
                p.draw_line((x - r, y), (x + r, y), s as f64 * 1.5, INK);
                if matches!(icon, Icon::Plus) {
                    p.draw_line((x, y - r), (x, y + r), s as f64 * 1.5, INK);
                }
            }
        }
    }
    fn label(
        &self,
        p: &mut Canvas,
        rect: Rect,
        text: &str,
        size: f32,
        color: [u8; 4],
        leading: bool,
    ) {
        let padding = px(6, self.scale);
        let text = elide(&self.ui, text, size, rect.width.saturating_sub(padding * 2));
        let x = rect.x
            + if leading {
                padding
            } else {
                (rect
                    .width
                    .saturating_sub(text_width(&self.ui, &text, size) as u32))
                    / 2
            };
        p.draw_text_vertically_centered(
            &self.ui,
            TextLine::new(x, rect.y, rect.height),
            size,
            &text,
            color,
        );
    }
    fn item_label(&self, p: &mut Canvas, rect: Rect, text: &str, size: f32, color: [u8; 4]) {
        let text = elide(&self.item, text, size, rect.width);
        let width = text_width(&self.item, &text, size).ceil() as u32;
        p.draw_text_vertically_centered(
            &self.item,
            TextLine::new(
                rect.x + rect.width.saturating_sub(width) / 2,
                rect.y,
                rect.height,
            ),
            size,
            &text,
            color,
        );
    }
}

struct WrappedRows {
    source: std::sync::Weak<Evaluation>,
    scale: f32,
    rows: Rc<[Row]>,
}

struct Row {
    lines: Vec<String>,
    modifier: Option<usize>,
    separator: bool,
    query: Option<Target>,
}
impl Row {
    fn height(&self) -> f32 {
        self.lines.len() as f32 * 20.0
            + if self.separator {
                ITEM_SEPARATOR as f32
            } else {
                0.0
            }
    }
}
enum Icon {
    Close,
    Minus,
    Plus,
    Market,
    Settings,
    Refresh,
}
fn u(s: f32) -> u32 {
    s.round().max(1.0) as u32
}
fn rarity_color(rarity: &str) -> [u8; 4] {
    match rarity.to_ascii_lowercase().as_str() {
        "rare" => rgba(255, 255, 119, 255),
        "unique" => rgba(175, 96, 37, 255),
        "magic" => BLUE,
        "gem" => rgba(27, 162, 155, 255),
        "currency" => rgba(170, 158, 130, 255),
        "quest" => rgba(74, 230, 58, 255),
        _ => rgba(200, 200, 200, 255),
    }
}

fn age(indexed: Option<u64>, now: u64) -> String {
    let Some(indexed) = indexed else {
        return "-".into();
    };
    let seconds = now.saturating_sub(indexed);
    let (value, unit) = if seconds >= 86400 {
        (seconds / 86400, "d")
    } else if seconds >= 3600 {
        (seconds / 3600, "h")
    } else if seconds >= 60 {
        (seconds / 60, "m")
    } else {
        (seconds, "s")
    };
    format!("{value}{unit} ago")
}

pub(in crate::presentation) fn current_time() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}
fn px(value: u32, s: f32) -> u32 {
    (value as f32 * s).round() as u32
}
fn cell(r: Rect, from: f32, to: f32) -> Rect {
    Rect {
        x: r.x + (r.width as f32 * from) as u32,
        width: (r.width as f32 * (to - from)) as u32,
        ..r
    }
}
fn fill(p: &mut Canvas, r: Rect, c: [u8; 4]) {
    p.fill_rounded_rect(r.x, r.y, r.width, r.height, 0, c);
}
fn surface(
    p: &mut Canvas,
    r: Rect,
    radius: u32,
    border: [u8; 4],
    background: [u8; 4],
    stroke: u32,
) {
    p.fill_rounded_rect(r.x, r.y, r.width, r.height, radius, border);
    let inner = r.inset(stroke);
    p.fill_rounded_rect(
        inner.x,
        inner.y,
        inner.width,
        inner.height,
        radius.saturating_sub(stroke),
        background,
    );
}
fn frame(p: &mut Canvas, r: Rect, c: [u8; 4], w: u32) {
    for edge in [
        Rect { height: w, ..r },
        Rect {
            y: r.y + r.height.saturating_sub(w),
            height: w,
            ..r
        },
        Rect { width: w, ..r },
        Rect {
            x: r.x + r.width.saturating_sub(w),
            width: w,
            ..r
        },
    ] {
        fill(p, edge, c);
    }
}
fn search_ornament_rects(button: Rect, scale: f32, offset: u32) -> [Rect; 2] {
    let width = px(24, scale);
    let height = px(20, scale);
    let protrusion = px(offset, scale).saturating_sub(u(scale));
    [
        button.x.saturating_sub(protrusion),
        (button.x + button.width + protrusion).saturating_sub(width),
    ]
    .map(|x| Rect {
        x,
        y: button.y + button.height.saturating_sub(height) / 2,
        width,
        height,
    })
}

fn elide(font: &CachedFont, text: &str, size: f32, width: u32) -> String {
    if text_width(font, text, size) <= width as f32 {
        return text.into();
    }
    let mut result = text.to_owned();
    while !result.is_empty() && text_width(font, &format!("{result}..."), size) > width as f32 {
        result.pop();
    }
    format!("{result}...")
}
fn wrap(font: &CachedFont, text: &str, size: f32, width: u32) -> Vec<String> {
    wrap_text(font, text, size, width as f32)
        .into_iter()
        .map(str::to_owned)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn async_evaluate_packet_keeps_editor_ink_after_edit_and_drop() {
        use std::{
            sync::{Arc, mpsc},
            time::{Duration, Instant},
        };
        for scale in [1.0, 1.2] {
            let size = (1920, 1080);
            let mut view = EvaluatePanel::new().unwrap();
            let mut oracle = EvaluatePanel::new().unwrap();
            let mut model = fixture();
            model.level.enabled = true;
            let interaction = Interaction {
                focus: Some(Target::LevelMinimum),
                ..Interaction::default()
            };
            let frame = || Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.0,
            };
            view.begin_edit(Target::LevelMinimum, "83", true);
            oracle.begin_edit(Target::LevelMinimum, "83", true);
            view.prepare(frame(), &model, &interaction).unwrap();
            let repair = retinue_render::damage::Damage::Full.regions(size);
            let (wake, wakes) = mpsc::channel();
            let mut job = view
                .prepare_packet(
                    &repair,
                    Arc::new(move || {
                        let _ = wake.send(());
                    }),
                )
                .unwrap();
            view.begin_edit(Target::LevelMinimum, "999", false);
            drop(view);
            let deadline = Instant::now() + Duration::from_secs(10);
            let packet = loop {
                if let Some(packet) = job.poll() {
                    break packet.unwrap();
                }
                wakes
                    .recv_timeout(deadline.saturating_duration_since(Instant::now()))
                    .unwrap();
            };
            let actual = std::thread::spawn(move || {
                let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
                let mut painter =
                    Painter::with_threads(&mut pixels, size.0, size.1, std::num::NonZeroU32::MIN)
                        .unwrap();
                packet.draw(&mut painter);
                painter.finish().unwrap();
                pixels
            })
            .join()
            .unwrap();
            let mut expected = vec![0; actual.len()];
            oracle
                .paint(&mut expected, frame(), &model, &interaction)
                .unwrap();
            assert_same_pixels(&actual, &expected, size.0, "async editor");
        }
    }

    fn assert_same_pixels(actual: &[u8], expected: &[u8], width: u32, label: &str) {
        // Native clipping can round antialiased coverage by one channel level.
        if let Some(index) = actual
            .iter()
            .zip(expected)
            .position(|(a, b)| a.abs_diff(*b) > 1)
        {
            panic!(
                "{label}: mismatch at {},{}: {} != {}",
                (index / 4) % width as usize,
                (index / 4) / width as usize,
                actual[index],
                expected[index],
            );
        }
    }

    #[test]
    fn acquired_surface_drag_and_hover_match_full_paint() {
        check_acquired_surface(retinue_render::surface::experiment::Transfer::Previous);
    }

    #[test]
    fn region_first_drag_and_hover_match_full_paint() {
        check_acquired_surface(retinue_render::surface::experiment::Transfer::PreviousRegions);
    }

    fn check_acquired_surface(transfer: retinue_render::surface::experiment::Transfer) {
        for scale in [1.0, 1.25, 2.0] {
            let size = (2560, 1440);
            let mut view = EvaluatePanel::new().unwrap();
            let mut oracle = EvaluatePanel::new().unwrap();
            let model = fixture();
            let mut interaction = Interaction::default();
            let mut surface = retinue_render::surface::experiment::Trial::new(size, 3, transfer);
            let mut expected = vec![0; (size.0 * size.1 * 4) as usize];
            let mut reduced = false;
            let mut reused_panel = false;
            for step in 0..12 {
                interaction.position = Some((120 + step * 9, 50 + step * 2));
                interaction.hover = (step % 3 == 1).then_some(Target::Close);
                interaction.tooltip = (4..7).contains(&step);
                let frame = || Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                };
                view.prepare(frame(), &model, &interaction).unwrap();
                surface.invalidate(Damage::Full);
                let slot = step as usize % 3;
                let pass = view.begin_frame();
                let submission = surface
                    .paint(
                        slot,
                        view.paint_scene().unwrap(),
                        pass.threads(),
                        |painter, repair| {
                            view.prepared = Some(frame());
                            reduced |= repair.area() < u64::from(size.0) * u64::from(size.1);
                            view.prepare_rasters(repair);
                            view.draw_prepared(painter, repair)
                        },
                    )
                    .unwrap()
                    .unwrap();
                reused_panel |= submission.copied_pixels
                    > u64::from(view.panel.width) * u64::from(view.panel.height) / 2;
                oracle
                    .paint(&mut expected, frame(), &model, &interaction)
                    .unwrap();
                assert_same_pixels(
                    surface.pixels(slot),
                    &expected,
                    size.0,
                    &format!("drag scale={scale} step={step}"),
                );
            }
            assert!(reduced, "surface must discover movement without app hints");
            assert!(
                reused_panel,
                "panel backdrop must remain locally recorded at {scale}"
            );
        }
    }

    #[test]
    fn partial_hover_matches_full_paint_across_three_buffers() {
        use retinue_render::damage::{Damage, RepaintTracker};
        for (size, scale) in [
            ((1920, 1080), 1.0),
            ((2560, 1440), 1.25),
            ((2560, 1440), 2.0),
        ] {
            let mut view = EvaluatePanel::new().unwrap();
            let mut oracle = EvaluatePanel::new().unwrap();
            let model = fixture();
            let mut interaction = Interaction::default();
            let mut tracker = RepaintTracker::default();
            let mut buffers: Vec<_> = (0..3)
                .map(|_| {
                    tracker.add_buffer();
                    vec![113; (size.0 * size.1 * 4) as usize]
                })
                .collect();
            let mut full = vec![0; buffers[0].len()];
            let frame = || Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.0,
            };
            view.paint(&mut full, frame(), &model, &interaction)
                .unwrap();
            let mut targets = Vec::new();
            for hit in &view.hits {
                if !targets.contains(&Some(hit.target)) {
                    targets.push(Some(hit.target));
                }
            }
            targets.push(None);
            for (step, target) in targets.iter().cycle().take(targets.len() * 2).enumerate() {
                let old = interaction.hover;
                interaction.hover = *target;
                tracker.invalidate(view.target_damage(old).union(view.target_damage(*target)));
                let index = step % buffers.len();
                let plan = tracker.plan(index, size).unwrap();
                view.paint_region(
                    &mut buffers[index],
                    frame(),
                    &model,
                    &interaction,
                    &plan.repair,
                )
                .unwrap();
                oracle
                    .paint(&mut full, frame(), &model, &interaction)
                    .unwrap();
                assert_same_pixels(
                    &buffers[index],
                    &full,
                    size.0,
                    &format!("{target:?}, scale={scale}, step={step}, {plan:?}"),
                );
                tracker.submitted(index, plan.ticket);
            }
            // Removal of a translucent popup must also restore its old background.
            interaction.tooltip = true;
            interaction.hover = Some(Target::Close);
            tracker.invalidate(Damage::Full);
            let plan = tracker.plan(0, size).unwrap();
            view.paint_region(&mut buffers[0], frame(), &model, &interaction, plan.repair)
                .unwrap();
            tracker.submitted(0, plan.ticket);
            interaction.tooltip = false;
            interaction.hover = None;
            tracker.invalidate(Damage::Full);
            let plan = tracker.plan(0, size).unwrap();
            view.paint_region(&mut buffers[0], frame(), &model, &interaction, plan.repair)
                .unwrap();
            oracle
                .paint(&mut full, frame(), &model, &interaction)
                .unwrap();
            assert_same_pixels(&buffers[0], &full, size.0, "tooltip removal");
        }
    }

    #[test]
    fn partial_loading_pulse_and_editor_match_full_paint() {
        for scale in [1.0, 1.25, 2.0] {
            let size = (2560, 1440);
            let mut view = EvaluatePanel::new().unwrap();
            let mut oracle = EvaluatePanel::new().unwrap();
            let mut model = fixture();
            model.loading = true;
            let mut interaction = Interaction::default();
            let mut partial = vec![0; (size.0 * size.1 * 4) as usize];
            let mut full = partial.clone();
            let frame = |phase| Frame {
                size,
                scale,
                zoom: scale,
                phase,
            };
            view.paint(&mut partial, frame(0.0), &model, &interaction)
                .unwrap();
            for phase in [0.1, 0.5, 1.0, 0.6, 0.0] {
                let repair = view.animation_damage().bounds(size).unwrap();
                view.paint_region(&mut partial, frame(phase), &model, &interaction, repair)
                    .unwrap();
                oracle
                    .paint(&mut full, frame(phase), &model, &interaction)
                    .unwrap();
                assert_same_pixels(&partial, &full, size.0, "loading pulse");
            }
            model.loading = false;
            model.level.enabled = true;
            interaction.focus = Some(Target::LevelMinimum);
            view.paint(&mut partial, frame(0.0), &model, &interaction)
                .unwrap();
            oracle
                .paint(&mut full, frame(0.0), &model, &interaction)
                .unwrap();
            for select in [true, false] {
                view.begin_edit(Target::LevelMinimum, "83", select);
                oracle.begin_edit(Target::LevelMinimum, "83", select);
                let repair = view.target_damage(interaction.focus).bounds(size).unwrap();
                view.paint_region(&mut partial, frame(0.0), &model, &interaction, repair)
                    .unwrap();
                oracle
                    .paint(&mut full, frame(0.0), &model, &interaction)
                    .unwrap();
                assert_same_pixels(&partial, &full, size.0, "editor selection");
            }
        }
    }

    #[test]
    fn listing_ages_invalidate_at_the_next_displayed_boundary() {
        use retinue_render::damage::Damage;
        let data: serde_json::Value = serde_json::from_slice(include_bytes!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-reference.json"
        )))
        .unwrap();
        let mut model = fixture();
        let mut results: crate::data::evaluation::Results =
            serde_json::from_value(data["results"].clone()).unwrap();
        for listing in &mut results.listings {
            listing.indexed_at = Some(1000);
        }
        model.results = Some(results);
        let mut view = EvaluatePanel::new().unwrap();
        let mut oracle = EvaluatePanel::new().unwrap();
        view.time = 1000;
        let size = (1920, 1080);
        let frame = || Frame {
            size,
            scale: 1.25,
            zoom: 1.25,
            phase: 0.0,
        };
        let interaction = Interaction::default();
        let mut partial = vec![0; (size.0 * size.1 * 4) as usize];
        let mut full = partial.clone();
        view.paint(&mut partial, frame(), &model, &interaction)
            .unwrap();
        assert_eq!(view.age_deadline, Some(1001));
        assert_eq!(view.time_damage(1000), Damage::None);
        for now in [1001, 1059, 1060] {
            let repair = view.time_damage(now).bounds(size).unwrap();
            view.paint_region(&mut partial, frame(), &model, &interaction, repair)
                .unwrap();
            oracle.time = now;
            oracle
                .paint(&mut full, frame(), &model, &interaction)
                .unwrap();
            assert_same_pixels(&partial, &full, size.0, "listing age");
        }
        assert_eq!(view.age_deadline, Some(1120));
        assert_eq!(view.time_damage(1061), Damage::None);
        assert_ne!(view.time_damage(1000), Damage::None);
        view.preview_time = Some(1000);
        assert_eq!(view.time_damage(1200), Damage::None);
    }

    #[test]
    fn item_border_is_continuous_and_value_and_error_plaques_coexist() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        model.estimate = Some(crate::data::evaluation::Estimate {
            amount: 40.0,
            currency: "exalted".into(),
            uncertainty: None,
        });
        model.error = Some("Trade service unavailable".into());
        for scale in [1.0, 1.25, 2.0] {
            let size = (2560, 1440);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            let rows = view.rows(&model, scale);
            let layout = view
                .layout(size, (0, 0), scale, &rows, 0, true, &model)
                .unwrap();
            let item = layout.bounds(Node::Item);
            let card = layout.bounds(Node::Card);
            let estimate = layout.bounds(Node::Estimate);
            let error = layout.bounds(Node::Error);
            assert!(estimate.y.abs_diff(card.y + card.height + px(8, scale)) <= 1);
            assert!(
                error
                    .y
                    .abs_diff(estimate.y + estimate.height + px(8, scale))
                    <= 1
            );
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &Interaction {
                    position: Some((0, 0)),
                    ..Interaction::default()
                },
            )
            .unwrap();
            for x in [item.x, item.x + item.width - 1] {
                for y in item.y..item.y + item.height {
                    let index = (y * size.0 + x) as usize * 4;
                    assert_eq!(
                        &pixels[index..index + 4],
                        &rgba(35, 34, 29, 255),
                        "edge {x},{y} at {scale}"
                    );
                }
            }
        }
    }

    #[test]
    fn search_button_matches_reference_bounds_colors_and_ornament_hits() {
        let mut view = EvaluatePanel::new().unwrap();
        let size = (2560, 1440);
        let model = fixture();
        let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
        for scale in [1.0, 1.25, 2.0] {
            for hovered in [false, true] {
                let interaction = Interaction {
                    hover: hovered.then_some(Target::Search),
                    ..Interaction::default()
                };
                view.paint(
                    &mut pixels,
                    Frame {
                        size,
                        scale,
                        zoom: 1.0,
                        phase: 0.0,
                    },
                    &model,
                    &interaction,
                )
                .unwrap();
                let hits: Vec<_> = view
                    .hits
                    .iter()
                    .filter(|hit| hit.target == Target::Search)
                    .collect();
                assert_eq!(hits.len(), 3);
                let button = hits[0].rect;
                assert_eq!(
                    (button.width, button.height),
                    (px(400, scale), px(40, scale))
                );
                assert_eq!(button.x, view.panel.x + px(12, scale));
                let caps = search_ornament_rects(button, scale, if hovered { 14 } else { 10 });
                for (hit, cap) in hits[1..].iter().zip(caps) {
                    assert_eq!(hit.rect, cap);
                    assert_eq!((cap.width, cap.height), (px(24, scale), px(20, scale)));
                    assert_eq!(
                        view.hit(
                            (cap.x + cap.width / 2) as f64,
                            (cap.y + cap.height / 2) as f64
                        ),
                        Some(Target::Search)
                    );
                }
                let pixel = |x, y| {
                    &pixels[((y * size.0 + x) * 4) as usize..((y * size.0 + x) * 4 + 4) as usize]
                };
                for cap in caps {
                    let outside = (cap.x..cap.x + cap.width)
                        .filter(|&x| x < button.x || x >= button.x + button.width);
                    assert!(
                        outside
                            .into_iter()
                            .any(|x| (cap.y..cap.y + cap.height)
                                .any(|y| pixel(x, y)[..3].iter().any(|&channel| channel > 70))),
                        "no ornament ink outside the button at {cap:?}, scale {scale}, hover {hovered}"
                    );
                }
                assert_eq!(
                    pixel(button.x + button.width / 2, button.y),
                    rgba(118, 109, 78, 255)
                );
                assert_eq!(
                    pixel(button.x + px(40, scale), button.y + button.height / 2),
                    if hovered {
                        rgba(35, 34, 29, 255)
                    } else {
                        rgba(22, 21, 18, 255)
                    }
                );
            }
        }
        let mut loading = model;
        loading.loading = true;
        view.paint(
            &mut pixels,
            Frame {
                size,
                scale: 1.0,
                zoom: 1.0,
                phase: 0.0,
            },
            &loading,
            &Interaction::default(),
        )
        .unwrap();
        assert!(!view.hits.iter().any(|hit| hit.target == Target::Search));
    }

    #[test]
    fn title_bar_buttons_keep_reference_bounds_and_icon_color() {
        let mut view = EvaluatePanel::new().unwrap();
        let size = (2560, 1440);
        let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
        view.paint(
            &mut pixels,
            Frame {
                size,
                scale: 1.0,
                zoom: 1.0,
                phase: 0.0,
            },
            &fixture(),
            &Interaction::default(),
        )
        .unwrap();
        for (target, offset) in [
            (Target::Trade, 0),
            (Target::Menu(Menu::Settings), 367),
            (Target::Close, 396),
        ] {
            let rect = view
                .hits
                .iter()
                .find(|hit| hit.target == target)
                .unwrap()
                .rect;
            assert_eq!(rect.x, view.panel.x + offset);
            assert_eq!((rect.width, rect.height), (28, 28));
            let matches = (rect.y..rect.y + rect.height)
                .flat_map(|y| (rect.x..rect.x + rect.width).map(move |x| (x, y)))
                .filter(|&(x, y)| {
                    let index = ((y * size.0 + x) * 4) as usize;
                    pixels[index..index + 4] == rgba(115, 113, 94, 255)
                })
                .collect::<Vec<_>>();
            assert!(!matches.is_empty(), "{target:?}");
            assert!(matches.iter().all(|&(x, y)| x >= rect.x + 6
                && x < rect.x + 22
                && y >= rect.y + 6
                && y < rect.y + 22));
        }
    }

    #[test]
    fn item_colors_match_reference_without_changing_control_colors() {
        for (rarity, rgb) in [
            ("Normal", [200, 200, 200]),
            ("Magic", [136, 136, 255]),
            ("Rare", [255, 255, 119]),
            ("Unique", [175, 96, 37]),
            ("Gem", [27, 162, 155]),
            ("Currency", [170, 158, 130]),
            ("Quest", [74, 230, 58]),
        ] {
            assert_eq!(rarity_color(rarity), rgba(rgb[0], rgb[1], rgb[2], 255));
        }

        let mut view = EvaluatePanel::new().unwrap();
        let size = (2560, 1440);
        let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
        view.paint(
            &mut pixels,
            Frame {
                size,
                scale: 1.0,
                zoom: 1.0,
                phase: 0.0,
            },
            &fixture(),
            &Interaction::default(),
        )
        .unwrap();
        for color in [
            rgba(127, 127, 127, 255),
            rgba(255, 255, 255, 255),
            rgba(255, 255, 119, 255),
            rgba(159, 157, 138, 255),
        ] {
            assert!(
                pixels.chunks_exact(4).any(|pixel| pixel == color),
                "{color:?}"
            );
        }
    }

    #[test]
    fn menus_capture_hits_and_scale_without_clipping() {
        let mut view = EvaluatePanel::new().unwrap();
        let model = fixture();
        for (size, scale) in [
            ((1920, 1080), 1.0),
            ((2560, 1440), 1.25),
            ((1280, 720), 1.5),
        ] {
            for menu in [
                Menu::Settings,
                Menu::League,
                Menu::Rarity,
                Menu::Status,
                Menu::Currency,
                Menu::Indexed,
            ] {
                let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
                let mut interaction = Interaction {
                    menu: Some(menu),
                    ..Interaction::default()
                };
                view.paint(
                    &mut pixels,
                    Frame {
                        size,
                        scale,
                        zoom: scale,
                        phase: 0.0,
                    },
                    &model,
                    &interaction,
                )
                .unwrap();
                assert!(view.bounds.x + view.bounds.width <= size.0);
                assert!(view.bounds.y + view.bounds.height <= size.1);
                let popup = view
                    .hits
                    .iter()
                    .find(|h| h.target == Target::Popup)
                    .unwrap()
                    .rect;
                assert_eq!(
                    view.hit((popup.x + 1) as f64, (popup.y + 1) as f64),
                    Some(Target::Popup)
                );
                assert_eq!(
                    view.hit((view.panel.x + 1) as f64, (view.panel.y + 1) as f64),
                    Some(Target::DismissMenu)
                );
                if menu != Menu::Settings {
                    let count = menu.choices(&model).count();
                    assert_eq!(
                        view.hits
                            .iter()
                            .filter(|h| matches!(h.target, Target::Option(_, _)))
                            .count(),
                        count
                    );
                }
                for hit in view.hits.iter().filter(|h| {
                    matches!(
                        h.target,
                        Target::Option(_, _) | Target::ScaleUp | Target::ScaleDown
                    )
                }) {
                    let x = (hit.rect.x + hit.rect.width / 2) as f64;
                    let y = (hit.rect.y + hit.rect.height / 2) as f64;
                    assert!(popup.contains(x, y));
                    assert_eq!(view.hit(x, y), Some(hit.target));
                }
                assert!(interaction.close_popup());
                assert!(!interaction.close_popup());
            }
        }
    }

    #[test]
    fn quota_strip_scales_and_repairs_only_its_region() {
        use std::time::{Duration, Instant};
        for scale in [1.0, 1.25, 1.5] {
            let size = (2560, 1440);
            let mut view = EvaluatePanel::new().unwrap();
            let mut model = fixture();
            let now = Instant::now();
            model.budget.observe(
                crate::domain::budget::Snapshot {
                    observed_at_ms: 1,
                    retry_after_ms: 10_000,
                    windows: vec![],
                },
                now - Duration::from_millis(5300),
            );
            model.budget.tick(now - Duration::from_millis(300));
            model.retry_at = model.budget.retry_at();
            let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            let rect = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::RateBudget)
                .unwrap()
                .rect;
            assert_eq!(rect.width, px(400, scale));
            let tree = view.layout_scene.borrow();
            let logical = tree
                .named_bounds(Key::from(Node::RateBudget))
                .unwrap()
                .unwrap()
                .layout;
            assert_eq!(logical.height, 3.0 * scale);
            assert!(rect.height.abs_diff(px(3, scale)) <= 1);
            let pixel = |x| {
                let i = (((rect.y + rect.height / 2) * size.0 + x) * 4) as usize;
                &pixels[i..i + 4]
            };
            assert_eq!(pixel(rect.x + rect.width / 4), rgba(11, 11, 11, 255));
            assert_eq!(pixel(rect.x + 3 * rect.width / 4), rgba(118, 109, 78, 255));
            assert_eq!(view.budget_damage(view.budget_fill), Damage::None);
            assert!(matches!(view.budget_damage((0.4, true)), Damage::Rect(_)));
        }
    }

    #[test]
    fn wrapped_rows_follow_item_and_effective_scale_not_filter_edits() {
        let mut panel = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        let a = panel.rows(&model, 1.0);
        model.invalidate();
        assert!(Rc::ptr_eq(&a, &panel.rows(&model, 1.0)));
        let b = panel.rows(&model, 1.25);
        assert!(!Rc::ptr_eq(&a, &b));
        model.edit_evaluation().item.item_level = Some(42);
        let c = panel.rows(&model, 1.25);
        assert!(!Rc::ptr_eq(&b, &c));
        assert!(c.iter().any(|row| row.lines == ["Item Level: 42"]));
        model.copy();
        assert!(panel.rows(&model, 1.25).is_empty());
    }

    #[test]
    fn ready_and_results_have_distinct_sections() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        let rows = view.rows(&model, 1.0);
        let ready = view
            .layout((1920, 1080), (16, 32), 1.0, &rows, 0, true, &model)
            .unwrap();
        assert!(ready.find_bounds(Node::Search).is_some());
        assert!(ready.find_bounds(Node::Listings).is_none());
        model.results = Some(Default::default());
        let results = view
            .layout((1920, 1080), (16, 32), 1.0, &rows, 0, true, &model)
            .unwrap();
        assert!(results.find_bounds(Node::Search).is_none());
        assert_eq!(
            results.bounds(Node::Table).height + results.bounds(Node::Listings).height,
            300
        );
        assert_eq!(ready.bounds(Node::Header), results.bounds(Node::Header));
    }

    #[test]
    fn result_link_refresh_and_unresolved_rows_keep_distinct_scaled_targets() {
        for scale in [1.0, 1.25, 1.5] {
            let mut view = EvaluatePanel::new().unwrap();
            let mut model = fixture();
            model.edit_evaluation().item.modifiers[0].supported = false;
            model.edit_evaluation().item.modifiers[0].resolution = Some("unknown".into());
            model.results = Some(Default::default());
            let size = (2560, 1440);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            for target in [
                Target::TradeLink,
                Target::Search,
                Target::ReadOnlyModifier(0),
            ] {
                let rect = view
                    .hits
                    .iter()
                    .find(|hit| hit.target == target)
                    .unwrap()
                    .rect;
                assert_eq!(
                    view.hit(
                        (rect.x + rect.width / 2) as f64,
                        (rect.y + rect.height / 2) as f64
                    ),
                    Some(target)
                );
            }
            assert!(!view.hits.iter().any(|hit| matches!(
                hit.target,
                Target::Minimum(0) | Target::Maximum(0) | Target::Modifier(0)
            )));
            let refresh = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::Search)
                .unwrap()
                .rect;
            assert_eq!(refresh.width, px(16, scale));
            assert_eq!(refresh.height, px(16, scale));
        }
    }

    #[test]
    fn leaving_the_panel_releases_editing_without_clearing_the_search() {
        let mut interaction = Interaction {
            focus: Some(Target::Minimum(0)),
            hover: Some(Target::Minimum(0)),
            tooltip: true,
            scroll: 3,
            position: Some((400, 200)),
            ..Interaction::default()
        };
        interaction.leave_panel();
        assert_eq!(interaction.focus, None);
        assert_eq!(interaction.hover, None);
        assert!(!interaction.tooltip);
        assert_eq!(interaction.scroll, 3);
        assert_eq!(interaction.position, Some((400, 200)));
    }

    #[test]
    fn focusing_only_accepts_included_fields_without_changing_the_query() {
        let mut model = fixture();
        model.filters[0].enabled = true;
        model.filters[0].min = "9".into();
        model.results = Some(Default::default());
        let mut interaction = Interaction::default();
        assert!(interaction.focus_field(Target::Minimum(0), &model));
        for target in [Target::Minimum(1), Target::Maximum(99), Target::Modifier(0)] {
            assert!(!interaction.focus_field(target, &model));
            assert_eq!(interaction.focus, Some(Target::Minimum(0)));
        }
        assert!(interaction.focus_field(Target::Maximum(0), &model));
        assert_eq!(model.filters[0].min, "9");
        assert!(!model.filters[1].enabled);
        assert_eq!(model.generation, 0);
        assert!(model.results.is_some());
    }

    #[test]
    fn wrapped_item_lines_fit_the_same_metrics_used_for_painting() {
        let view = EvaluatePanel::new().unwrap();
        let text = "Conjure Azmeri wisps to engulf a Rare Beast for a duration, Hindering them. If you defeat the Beast while it is engulfed in wisps, it will be captured by this gem.";
        for scale in [1.0, 1.05, 1.2, 1.25, 1.5] {
            let size = ITEM_TEXT_SIZE * scale;
            let width = ((CONTENT - 32.0) * scale) as u32;
            for line in wrap(&view.item, text, size, width) {
                assert!(
                    text_width(&view.item, &line, size) <= width as f32,
                    "{scale}: {line}"
                );
            }
        }
    }

    #[test]
    fn item_font_matches_reference_face_metrics_at_fractional_scales() {
        let view = EvaluatePanel::new().unwrap();
        for (text, size, width) in [
            ("Gloom Finger", 19.0, 122.118),
            ("Gold Ring", 19.0, 90.037),
            ("Modifiable", ITEM_TEXT_SIZE, 72.457),
        ] {
            for scale in [1.0, 1.05, 1.2, 1.25, 1.5] {
                let actual = text_width(&view.item, text, size * scale);
                assert!(
                    (actual - width * scale).abs() < 0.002,
                    "{text} at {scale}: {actual}"
                );
            }
        }
    }

    #[test]
    fn repeated_frames_and_returning_to_a_scale_reuse_resources() {
        let mut view = EvaluatePanel::new().unwrap();
        let model = fixture();
        let mut interaction = Interaction::default();
        let mut pixels = vec![0; 1920 * 1080 * 4];
        for scale in [1.0, 1.25] {
            view.paint(
                &mut pixels,
                Frame {
                    size: (1920, 1080),
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &interaction,
            )
            .unwrap();
        }
        let chrome_misses = view.artwork.cache_stats().misses;
        for scale in [1.0, 1.25, 1.0] {
            interaction.hover = Some(Target::Search);
            view.paint(
                &mut pixels,
                Frame {
                    size: (1920, 1080),
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &interaction,
            )
            .unwrap();
            assert_eq!(view.artwork.cache_stats().misses, chrome_misses);
            assert!(
                view.artwork.cache_stats().cached_bytes <= view.artwork.cache_stats().budget_bytes
            );
        }
    }

    #[test]
    fn queued_thread_counts_match_at_fractional_scales() {
        for scale in [1.0, 1.2, 1.25, 1.5, 2.0] {
            let size = (1920, 1080);
            let mut reference = None;
            for threads in [1, 2, 3, 4, 6, 8] {
                let mut view = EvaluatePanel::new().unwrap();
                view.render_budget = std::num::NonZeroU32::new(threads).unwrap();
                let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
                view.paint(
                    &mut pixels,
                    Frame {
                        size,
                        scale,
                        zoom: scale,
                        phase: 0.0,
                    },
                    &fixture(),
                    &Interaction::default(),
                )
                .unwrap();
                if let Some(reference) = &reference {
                    assert!(
                        &pixels == reference,
                        "pixel mismatch: scale {scale}, threads {threads}"
                    );
                } else {
                    reference = Some(pixels);
                }
            }
        }
    }

    #[test]
    fn league_menu_scrolls_and_keeps_options_inside_the_popup() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        let evaluation = model.edit_evaluation();
        evaluation.leagues = (0..60)
            .map(|i| crate::data::evaluation::League {
                id: format!("league-{i}"),
                text: format!("League {i}"),
            })
            .collect();
        model.league = "league-59".into();
        assert_eq!(model.choice_label("league"), "League 59");
        let size = (1280, 720);
        let interaction = Interaction {
            menu: Some(Menu::League),
            menu_scroll: usize::MAX,
            position: Some((1200, 700)),
            ..Default::default()
        };
        view.prepare(
            Frame {
                size,
                scale: 1.5,
                zoom: 1.5,
                phase: 0.0,
            },
            &model,
            &interaction,
        )
        .unwrap();
        let popup = view
            .hits
            .iter()
            .find(|h| h.target == Target::Popup)
            .unwrap()
            .rect;
        assert!(popup.x + popup.width <= size.0);
        assert!(popup.y + popup.height <= size.1);
        let options: Vec<_> = view
            .hits
            .iter()
            .filter(|h| matches!(h.target, Target::Option(Menu::League, _)))
            .collect();
        assert_eq!(options.len(), view.visible_options);
        assert_eq!(
            options.last().unwrap().target,
            Target::Option(Menu::League, 59)
        );
        for option in options {
            assert_eq!(option.rect.intersection(popup), option.rect);
        }
    }

    #[test]
    fn refreshing_sort_keeps_the_results_geometry() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        model.results = Some(Default::default());
        let render = Frame {
            size: (1920, 1080),
            scale: 1.0,
            zoom: 1.0,
            phase: 0.0,
        };
        let interaction = Interaction::default();
        view.prepare(render, &model, &interaction).unwrap();
        let previous = view.bounds;
        let table = view
            .hits
            .iter()
            .find(|h| h.target == Target::Results)
            .unwrap()
            .rect;
        model.descending = true;
        model.refresh_results();
        for loading in [false, true] {
            model.loading = loading;
            view.prepare(render, &model, &interaction).unwrap();
            assert_eq!(view.bounds, previous);
            assert_eq!(
                view.hits
                    .iter()
                    .find(|h| h.target == Target::Results)
                    .unwrap()
                    .rect,
                table
            );
        }
    }

    #[test]
    #[ignore = "make bench-overlays"]
    fn overlay_benchmark() {
        let mut cases = Vec::new();
        let mut modes = [("inline", false), ("queued", true)];
        let run = std::env::var("RETINUE_BENCH_RUN_INDEX")
            .unwrap_or_default()
            .parse::<usize>()
            .unwrap_or(0);
        modes.rotate_left(run % 2);
        for size in [(1920, 1080), (2560, 1440)] {
            for scale in [1.0, 1.2, 1.5] {
                for scenario in [
                    "warm-repaint",
                    "hover",
                    "hover-partial",
                    "listing-scroll",
                    "scale-change",
                ] {
                    for (label, queued) in modes {
                        let name = format!("{scenario}-{label}");
                        if !crate::render_bench::selected(&name) {
                            continue;
                        }
                        cases.push(crate::render_bench::measure(
                        &name,
                        size,
                        scale,
                        || {
                            let data: serde_json::Value = serde_json::from_slice(include_bytes!(
                                concat!(env!("CARGO_MANIFEST_DIR"), "/tests/fixtures/evaluate-reference.json")))
                            .unwrap();
                            let mut model = EvaluateModel::new("Forbidden Rites".into());
                            model.evaluated(
                                0,
                                serde_json::from_value(data["evaluation"].clone()).unwrap(),
                            );
                            if scenario == "listing-scroll" {
                                let mut results: crate::data::evaluation::Results =
                                    serde_json::from_value(data["results"].clone()).unwrap();
                                results.listings = results
                                    .listings
                                    .iter()
                                    .cloned()
                                    .cycle()
                                    .take(results.listings.len() * 10)
                                    .collect();
                                model.results = Some(results);
                            }
                            let mut view = EvaluatePanel::new().unwrap();
                            view.render_budget = crate::render_bench::render_threads();
                            let host = retinue_render::RenderHost::new(retinue_render::HostPolicy {
                                threads: view.render_budget.get(),
                                analysis: retinue_render::AnalysisPolicy::disabled(),
                                ..retinue_render::HostPolicy::overlay()
                            });
                            view.composition.set_render_host(host.clone());
                            let (send, wake) = std::sync::mpsc::channel();
                            if queued {
                                view.set_layout_execution(retinue_ui::runtime::LayoutExecution::new(
                                    &host, std::sync::Arc::new(move || { let _ = send.send(()); }),
                                ));
                            }
                            (
                                view,
                                model,
                                Interaction::default(),
                                vec![0; (size.0 * size.1 * 4) as usize],
                                wake,
                                0_usize,
                            )
                        },
                        |(view, model, interaction, pixels, wake, waits), index| {
                            let previous = interaction.hover;
                            if matches!(scenario, "hover" | "hover-partial") {
                                interaction.hover = (index % 2 == 0).then_some(Target::Search);
                            }
                            if scenario == "listing-scroll" {
                                interaction.scroll = index % 10;
                            }
                            let scale = if scenario == "scale-change" && index % 2 == 0 {
                                scale * 1.05
                            } else {
                                scale
                            };
                            let repair = if scenario == "hover-partial" {
                                view.target_damage(previous).union(view.target_damage(interaction.hover))
                                    .bounds(size).unwrap()
                            } else {
                                Rect { x: 0, y: 0, width: size.0, height: size.1 }
                            };
                            let frame = Frame {
                                    size,
                                    scale,
                                    zoom: scale,
                                    phase: 0.0,
                                };
                            let deadline = std::time::Instant::now() + std::time::Duration::from_secs(10);
                            while view.poll_prepare(frame, model, interaction).unwrap().is_pending() {
                                *waits += 1;
                                wake.recv_timeout(deadline.saturating_duration_since(std::time::Instant::now())).unwrap();
                            }
                            view.paint_prepared(pixels, repair).unwrap();
                        },
                        |(view, _, _, pixels, _, waits)| {
                            assert_eq!(view.layout_execution.is_some(), queued);
                            assert!(queued || *waits == 0, "inline layout cannot await a worker");
                            let chrome = view.artwork.cache_stats();
                            serde_json::json!({
                                "canvas_bytes": pixels.len(),
                                "final_pixels": crate::render_bench::pixel_fingerprint(pixels),
                                "layout_waits": waits,
                                "repair_pixels": if scenario == "hover-partial" {
                                    view.target_damage(Some(Target::Search)).bounds(size)
                                        .map_or(0, |rect| u64::from(rect.width) * u64::from(rect.height))
                                } else {
                                    u64::from(size.0) * u64::from(size.1)
                                },
                                "render_threads": view.render_threads,
                                "phase_totals_ns": {
                                    "frames": view.composition.profile.frames,
                                    "layer_updates": view.composition.profile.layer_updates,
                                    "description": view.paint_profile[0],
                                    "scene_update": view.composition.profile.update_ns,
                                    "prepare": view.composition.profile.prepare_ns,
                                    "submit": view.composition.profile.submit_ns,
                                    "promoted_layers": view.composition.profile.promoted_layers,
                                    "demoted_layers": view.composition.profile.demoted_layers,
                                    "peak_layer_bytes": view.composition.profile.peak_layer_bytes,
                                    "simplified_commands": view.composition.profile.simplified_commands,
                                    "finish": view.paint_profile[1],
                                },
                                "chrome_cache": {
                                    "entries": chrome.entries,
                                    "cached_bytes": chrome.cached_bytes,
                                    "live_bytes": chrome.live_bytes,
                                    "retained_bytes": chrome.retained_bytes,
                                    "hits": chrome.hits,
                                    "misses": chrome.misses,
                                    "evictions": chrome.evictions,
                                },
                                "scale_kind": "UI scale at DPR 1",
                                "assets": "embedded chrome; no network",
                                "note": "forces paint; a clean live view would skip painting"
                            })
                        },
                    ));
                    }
                }
            }
        }
        crate::render_bench::report("poe2", cases);
    }

    #[test]
    fn dragging_repairs_old_and_new_content_across_buffer_ages() {
        use retinue_render::damage::RepaintTracker;

        let size = (1920, 1080);
        for scale in [1.0, 1.25, 1.5] {
            let mut view = EvaluatePanel::new().unwrap();
            let mut reference = EvaluatePanel::new().unwrap();
            let model = fixture();
            let mut interaction = Interaction::default();
            let mut repaint = RepaintTracker::default();
            let mut buffers = vec![vec![0; (size.0 * size.1 * 4) as usize]; 3];
            for _ in &buffers {
                repaint.add_buffer();
            }
            let render = Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.0,
            };
            for (frame, position) in [
                (40, 20),
                (56, 32),
                (80, 40),
                (70, 28),
                (1400, 900),
                (1000, 0),
                (60, 60),
                (80, 80),
                (100, 100),
            ]
            .into_iter()
            .enumerate()
            {
                let previous = view.bounds;
                interaction.position = Some(position);
                interaction.menu = (frame == 2).then_some(Menu::Settings);
                let damage = view
                    .prepare(render, &model, &interaction)
                    .unwrap()
                    .union(Damage::rect(previous));
                if frame == 1 {
                    let area: u64 = damage
                        .regions(size)
                        .rects()
                        .iter()
                        .map(|r| u64::from(r.width) * u64::from(r.height))
                        .sum();
                    assert!(
                        area < u64::from(size.0) * u64::from(size.1) / 2,
                        "drag damaged too much at {scale}: {damage:?}"
                    );
                }
                repaint.invalidate(damage);
                let index = frame % buffers.len();
                let plan = repaint.plan(index, size).unwrap();
                view.paint_prepared(&mut buffers[index], plan.repair)
                    .unwrap();
                repaint.submitted(index, plan.ticket);
                let mut full = vec![0; buffers[index].len()];
                reference
                    .paint(&mut full, render, &model, &interaction)
                    .unwrap();
                assert_same_pixels(&buffers[index], &full, size.0, "drag repair");
            }
        }
    }

    fn fixture() -> EvaluateModel {
        let data: serde_json::Value = serde_json::from_slice(include_bytes!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-preview.json"
        )))
        .unwrap();
        let mut m = EvaluateModel::new("Standard".into());
        m.evaluated(
            0,
            serde_json::from_value(data["evaluation"].clone()).unwrap(),
        );
        m
    }
    #[test]
    fn title_stays_draggable_beside_the_league_link() {
        let mut view = EvaluatePanel::new().unwrap();
        for scale in [1.0, 1.25, 1.5] {
            let size = (1920, 1080);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &fixture(),
                &Interaction::default(),
            )
            .unwrap();
            let league = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::Menu(Menu::League))
                .unwrap()
                .rect;
            let y = (league.y + league.height / 2) as f64;
            assert_eq!(
                view.hit((league.x - px(12, scale)) as f64, y),
                Some(Target::Drag)
            );
            assert_eq!(
                view.hit((league.x + league.width / 2) as f64, y),
                Some(Target::Menu(Menu::League))
            );
            let regions = view.pointer_regions();
            assert!(!regions.iter().any(|rect| rect.contains(0.0, 0.0)));
            for hit in &view.hits {
                let x = (hit.rect.x + hit.rect.width / 2) as f64;
                let y = (hit.rect.y + hit.rect.height / 2) as f64;
                assert!(regions.iter().any(|rect| rect.contains(x, y)));
            }
        }
    }

    #[test]
    fn prepare_publishes_scaled_input_without_a_render_buffer() {
        let mut view = EvaluatePanel::new().unwrap();
        let model = fixture();
        for scale in [1.0, 1.25, 2.0] {
            let render = Frame {
                size: (2560, 1600),
                scale,
                zoom: scale,
                phase: 0.0,
            };
            view.prepare(render, &model, &Interaction::default())
                .unwrap();
            let publications = view.input_publications;
            view.prepare(
                Frame {
                    phase: 0.75,
                    ..render
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            assert_eq!(view.input_publications, publications);
            let close = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::Close)
                .unwrap()
                .rect;
            let point = (
                (close.x + close.width / 2) as f64,
                (close.y + close.height / 2) as f64,
            );
            assert_eq!(view.hit(point.0, point.1), Some(Target::Close));
            assert_eq!(
                view.pointer(
                    PointerPhase::Down(retinue_ui::input::Button::Primary),
                    Some(point)
                ),
                Some(Target::Close)
            );
            view.cancel_pointer();
            assert_eq!(
                view.pointer(
                    PointerPhase::Up(retinue_ui::input::Button::Primary),
                    Some(point)
                ),
                None
            );

            view.prepare(
                render,
                &model,
                &Interaction {
                    menu: Some(Menu::Settings),
                    ..Default::default()
                },
            )
            .unwrap();
            assert_eq!(view.input_publications, publications + 1);
            let popup = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::Popup)
                .unwrap()
                .rect;
            let point = (popup.x as f64 + 1.0, popup.y as f64 + 1.0);
            assert_eq!(view.hit(point.0, point.1), Some(Target::Popup));
            assert!(view.prepared.is_some());
        }
    }

    #[test]
    fn queued_layout_keeps_input_and_coalesces_the_latest_position() {
        use retinue_render::{
            HostPolicy, RenderHost,
            work::{Graph, Priority},
        };
        use std::{
            num::NonZeroUsize,
            sync::{Arc, mpsc},
            time::{Duration, Instant},
        };

        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        // The compact search-only panel fits below the executor's admission threshold.
        model.results = Some(Default::default());
        let mut frame = Frame {
            size: (2560, 1600),
            scale: 1.2,
            zoom: 1.2,
            phase: 0.0,
        };
        let mut interaction = Interaction::default();
        view.prepare(frame, &model, &interaction).unwrap();
        let bounds = view.bounds;
        let close = view
            .hits
            .iter()
            .find(|hit| hit.target == Target::Close)
            .unwrap()
            .rect;
        let point = (
            (close.x + close.width / 2) as f64,
            (close.y + close.height / 2) as f64,
        );
        let host = RenderHost::new(HostPolicy {
            threads: 2,
            ..HostPolicy::overlay()
        });
        let (send, wake) = mpsc::channel();
        view.set_layout_execution(retinue_ui::runtime::LayoutExecution::new(
            &host,
            Arc::new(move || {
                let _ = send.send(());
            }),
        ));
        let (release, blocked) = mpsc::channel();
        let (started, entered) = mpsc::channel();
        let mut graph = Graph::default();
        let width =
            NonZeroUsize::new(host.task_threads(std::num::NonZeroU32::MAX).get() as usize).unwrap();
        graph.add_owned(&[], width, move |_| {
            started.send(()).unwrap();
            blocked.recv_timeout(Duration::from_secs(10)).unwrap();
            Ok(())
        });
        host.executor()
            .submit(graph, Priority::Foreground, || {})
            .unwrap();
        entered.recv_timeout(Duration::from_secs(10)).unwrap();
        interaction.position = Some((20, 50));
        frame.scale = 1.3;
        let pending = view
            .poll_prepare(frame, &model, &interaction)
            .unwrap()
            .is_pending();
        let input = view.hit(point.0, point.1);
        let retained = view.bounds;
        interaction.position = Some((200, 100));
        frame.scale = 1.4;
        let latest = view.poll_prepare(frame, &model, &interaction).unwrap();
        release.send(()).unwrap();
        assert!(pending && latest.is_pending());
        assert_eq!(retained, bounds);
        assert_eq!(input, Some(Target::Close));
        let until = Instant::now() + Duration::from_secs(10);
        while view
            .poll_prepare(frame, &model, &interaction)
            .unwrap()
            .is_pending()
        {
            wake.recv_timeout(until.saturating_duration_since(Instant::now()))
                .unwrap();
        }
        let mut reference = EvaluatePanel::new().unwrap();
        reference.prepare(frame, &model, &interaction).unwrap();
        assert_eq!(view.bounds, reference.bounds);
        let hits = |panel: &EvaluatePanel| {
            panel
                .hits
                .iter()
                .map(|hit| (hit.target, hit.rect))
                .collect::<Vec<_>>()
        };
        assert_eq!(hits(&view), hits(&reference));
    }

    #[test]
    fn profile_controls_match_reference_padding_and_margins() {
        let mut view = EvaluatePanel::new().unwrap();
        for scale in [1.0, 1.25, 1.5] {
            let size = (1920, 1080);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &fixture(),
                &Interaction::default(),
            )
            .unwrap();
            let [exact, broad] = [
                (Target::Profile(Profile::Quick), "Quick Price"),
                (Target::Profile(Profile::Broad), "Broad (-10%)"),
            ]
            .map(|(target, label)| {
                let rect = view
                    .hits
                    .iter()
                    .find(|hit| hit.target == target)
                    .unwrap()
                    .rect;
                assert_eq!(rect.height, px(24, scale));
                assert_eq!(
                    rect.width,
                    text_width(&view.ui, label, 14.0 * scale).ceil() as u32 + px(24, scale)
                );
                assert_eq!(
                    view.hit(
                        (rect.x + px(12, scale)) as f64,
                        (rect.y + rect.height / 2) as f64
                    ),
                    Some(target)
                );
                rect
            });
            assert_eq!(broad.x - exact.x - exact.width, px(13, scale));
        }
    }

    #[test]
    fn crafting_base_profiles_fit_without_overlap() {
        let mut model = fixture();
        model.edit_evaluation().item.profiles = vec![Profile::Base, Profile::Quick, Profile::Broad];
        model.apply_profile(Profile::Base);
        let mut view = EvaluatePanel::new().unwrap();
        let size = (2560, 1440);
        for scale in [1.0, 1.25, 1.5] {
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            let hits: Vec<_> = view
                .hits
                .iter()
                .filter(|hit| matches!(hit.target, Target::Profile(_)))
                .collect();
            assert_eq!(hits.len(), 3);
            assert!(hits[0].rect.x >= view.bounds.x);
            assert!(hits[2].rect.x + hits[2].rect.width <= view.bounds.x + px(MAIN as u32, scale));
            for pair in hits.windows(2) {
                assert!(pair[0].rect.x + pair[0].rect.width < pair[1].rect.x);
            }
        }
    }

    #[test]
    fn profile_radio_uses_active_profile_after_filter_changes() {
        let mut view = EvaluatePanel::new().unwrap();
        let size = (1920, 1080);
        for (profile, target) in [
            (Profile::Quick, Target::Profile(Profile::Quick)),
            (Profile::Broad, Target::Profile(Profile::Broad)),
        ] {
            let mut model = fixture();
            model.apply_profile(profile);
            for filter in &mut model.filters {
                filter.enabled = false;
            }
            model.invalidate();
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale: 1.0,
                    zoom: 1.0,
                    phase: 0.0,
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            for hit in view
                .hits
                .iter()
                .filter(|hit| matches!(hit.target, Target::Profile(_)))
            {
                let index = ((hit.rect.y + 12) * size.0 + hit.rect.x + 12) as usize * 4;
                let pixel = &pixels[index..index + 4];
                let distance = pixel
                    .iter()
                    .zip(ACCENT)
                    .map(|(a, b)| a.abs_diff(b))
                    .max()
                    .unwrap();
                if hit.target == target {
                    assert!(distance <= 16, "selected center: {pixel:?}");
                } else {
                    assert!(distance > 64, "unselected center: {pixel:?}");
                }
            }
        }
    }

    #[test]
    fn scales_fields_and_keeps_hit_regions_aligned() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        model.filters[0].enabled = true;
        model.filters[2].enabled = true;
        for (size, scale) in [
            ((1920, 1080), 1.0),
            ((2560, 1440), 1.25),
            ((1280, 720), 1.5),
        ] {
            assert!(text_width(&view.ui, "200%", 11.0 * scale) <= px(48, scale) as f32 - 12.0);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale,
                    zoom: scale,
                    phase: 0.0,
                },
                &model,
                &Interaction::default(),
            )
            .unwrap();
            assert!(view.bounds.x + view.bounds.width <= size.0);
            assert!(view.bounds.y + view.bounds.height <= size.1);
            for hit in &view.hits {
                assert!(hit.rect.x + hit.rect.width <= size.0);
                assert!(hit.rect.y + hit.rect.height <= size.1);
                assert!(hit.rect.x >= view.bounds.x);
                assert!(hit.rect.x + hit.rect.width <= view.bounds.x + view.bounds.width);
                if let Target::Minimum(i) = hit.target {
                    let row = view
                        .hits
                        .iter()
                        .find(|h| h.target == Target::Modifier(i))
                        .unwrap()
                        .rect;
                    assert!(
                        (row.y as i32 + row.height as i32 / 2
                            - hit.rect.y as i32
                            - hit.rect.height as i32 / 2)
                            .abs()
                            <= 1
                    );
                    assert_eq!(
                        view.hit(
                            (hit.rect.x + hit.rect.width / 2) as f64,
                            (hit.rect.y + hit.rect.height / 2) as f64
                        ),
                        Some(Target::Minimum(i))
                    );
                    let max = view
                        .hits
                        .iter()
                        .find(|h| h.target == Target::Maximum(i))
                        .unwrap()
                        .rect;
                    assert_eq!(
                        view.hit(
                            (hit.rect.x + hit.rect.width + max.x) as f64 / 2.0,
                            (hit.rect.y + hit.rect.height / 2) as f64,
                        ),
                        Some(Target::Include(i))
                    );
                    let outside_field = ((hit.rect.y * size.0 + hit.rect.x - 2) * 4) as usize;
                    assert_eq!(
                        pixels[outside_field + 3],
                        255,
                        "range controls need an opaque backing"
                    );
                }
            }
            for (current, backwards, expected) in [
                (Target::Minimum(0), false, Some(Target::Maximum(0))),
                (Target::Maximum(0), false, Some(Target::Minimum(2))),
                (Target::Minimum(2), true, Some(Target::Maximum(0))),
                (Target::Maximum(2), false, Some(Target::Minimum(0))),
                (Target::Minimum(0), true, Some(Target::Maximum(2))),
                (Target::Minimum(1), false, None),
            ] {
                assert_eq!(view.next_field(Some(current), backwards, &model), expected);
            }
            assert!(!model.filters[1].enabled);
            assert!(pixels.chunks_exact(4).any(|p| p[3] > 0));
        }
        for filter in &mut model.filters {
            filter.enabled = false;
        }
        assert_eq!(
            view.next_field(Some(Target::Minimum(0)), false, &model),
            None
        );
    }
    #[test]
    fn item_column_is_inset_and_header_tracks_line_count() {
        let mut view = EvaluatePanel::new().unwrap();
        let model = fixture();
        for scale in [1.0, 1.25] {
            let rows = view.rows(&model, scale);
            for (two_titles, height) in [(false, 34), (true, 54)] {
                let layout = view
                    .layout((1920, 1080), (16, 32), scale, &rows, 0, two_titles, &model)
                    .unwrap();
                let main = layout.bounds(Node::Main);
                let header = layout.bounds(Node::Header);
                assert_eq!(header.x - main.x, px(12, scale));
                assert_eq!(header.width, px(400, scale));
                assert!((header.height as i32 - px(height, scale) as i32).abs() <= 1);
                assert_eq!(header.x, layout.bounds(Node::Search).x);
            }
        }
    }
    #[test]
    fn item_scroll_keeps_surviving_rows_and_retires_departed_names() {
        let mut view = EvaluatePanel::new().unwrap();
        let model = fixture();
        let rows = view.rows(&model, 1.0);
        let layout = |scroll| {
            view.layout((1920, 1080), (16, 32), 1.0, &rows, scroll, true, &model)
                .unwrap()
        };
        let address = |node| view.layout_scene.borrow().unique(Key::from(node)).unwrap();
        layout(0);
        let survivor = address(Node::Row(1)).unwrap();
        assert!(address(Node::Row(0)).is_some());
        layout(1);
        assert!(address(Node::Row(0)).is_none());
        assert_eq!(address(Node::Row(1)), Some(survivor));
        layout(0);
        assert!(address(Node::Row(0)).is_some());
        assert_eq!(address(Node::Row(1)), Some(survivor));
    }

    #[test]
    fn scrolling_never_moves_search_or_changes_panel_height() {
        let mut view = EvaluatePanel::new().unwrap();
        let mut model = fixture();
        let original = model.evaluation.as_ref().unwrap().item.modifiers.clone();
        for _ in 0..3 {
            model
                .edit_evaluation()
                .item
                .modifiers
                .extend(original.clone());
        }
        let rows = view.rows(&model, 1.25);
        let first = view
            .layout((2560, 1440), (100, 32), 1.25, &rows, 0, true, &model)
            .unwrap();
        for scroll in [1, 10, rows.len() - 1] {
            let next = view
                .layout((2560, 1440), (100, 32), 1.25, &rows, scroll, true, &model)
                .unwrap();
            assert_eq!(first.bounds(Node::Search), next.bounds(Node::Search));
            assert_eq!(first.bounds(Node::Root), next.bounds(Node::Root));
        }
    }
}
