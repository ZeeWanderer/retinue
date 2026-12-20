use super::artwork::Artwork;
use super::evaluate_model::{EvaluateModel, ItemAction, Side, number};
use super::evaluate_view::{EvaluateView, FILTER_HEIGHT, SECTION_GAP, STATUS_HEIGHT, TABLE_HEADER};
use crate::data::evaluation::{Evaluation, Inspection, Item, ListingSort, Profile};
use crate::domain::trade_site::TradeLanguage;
#[cfg(test)]
use retinue_render::painter::Painter;
use retinue_render::{
    Key,
    damage::Damage,
    painter::{CachedFont, TextLine, css_rgba as rgba},
};
use retinue_ui::drawing::text::{text_width, wrap_text};
use retinue_ui::{
    Rect,
    drawing::{LayeredDrawing, PixelCanvas as Canvas, PixelLayers as Recording},
    input::{Activation, ControlRegion, Controls, PointerPhase},
    line_edit::{Colors, LineEdit},
};
use std::rc::Rc;

pub(crate) mod direct;
#[cfg(test)]
mod fixture;
#[cfg(test)]
mod frame_control;
mod item_text;
pub(crate) mod keymap;
mod market;
mod notes;
mod offers;
mod plaques;
mod presets;
mod prices;
pub(crate) mod profiles;
mod quick;
pub(in crate::presentation) use quick::Hud;
mod recap;
mod results;
mod reveal;
mod tutorial;
pub(crate) mod warning_settings;
mod waystone;
mod wheel;
use waystone::WarningAction;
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
    Wiki,
    Trade,
    TradeLink,
    Listing(usize),
    CopyPrice(usize),
    ListingStats(usize),
    Results,
    ResultsScrollbar,
    ItemScroll,
    HiddenMods,
    ProfileEditor(profiles::Action),
    ProfileName,
    Note(crate::presentation::notes::Action),
    NoteField(crate::presentation::notes::Field),
    Preset(crate::presentation::presets::Action),
    PresetField(crate::presentation::presets::Field),
    Keymap(keymap::Action),
    EstimateInfo,
    ApplySuggestions,
    Variant(usize),
    EstimateAmount,
    RateBudget,
    ListingCurrency(usize),
    ListingWant(usize),
    TradeMethod(usize),
    ScaleDown,
    ScaleUp,
    ToggleXp,
    ToggleCorner,
    ToggleTips,
    DismissTip(crate::domain::preferences::tips::Tip),
    OpenSettings,
    OpenMarket,
    Offer(crate::presentation::offers::Action),
    ReplyField,
    Market(super::market::Action),
    MarketName,
    TradeUrl,
    MinPrice,
    ItemName,
    MaxPrice,
    ExchangeSide(Side),
    ExchangeSwap,
    ExchangeClear,
    GroupBySeller,
    StockMin,
    StockMax,
    AddStat,
    AddGroup,
    RemoveGroup,
    StatGroup(usize),
    GroupMin,
    GroupMax,
    ToggleStat(usize),
    BackToSearch,
    StatName,
    StatMin(usize),
    StatMax(usize),
    RemoveStat(usize),
    StatPage(usize),
    Suggestion(usize),
    ResetSession,
    ToggleMini,
    CycleAfk,
    ToggleAreaLog,
    RecapPage(RecapPage),
    TradeUnit,
    Warning(WarningAction),
    WarningSettings(warning_settings::Action),
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum RecapPage {
    #[default]
    Summary,
    Areas(usize),
    Trades(usize),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Menu {
    Settings,
    TradeLanguage,
    Profiles,
    Session,
    Offers,
    Waystones,
    Warning(usize),
    League,
    Rarity,
    Status,
    Currency,
    Indexed,
    GroupMode,
    StatOption(usize),
}

impl Menu {
    pub fn key(self) -> &'static str {
        match self {
            Self::Settings
            | Self::TradeLanguage
            | Self::Profiles
            | Self::Session
            | Self::Offers
            | Self::Waystones
            | Self::Warning(_)
            | Self::GroupMode
            | Self::StatOption(_) => "",
            Self::League => "league",
            Self::Rarity => "rarity",
            Self::Status => "status",
            Self::Currency => "currency",
            Self::Indexed => "indexed",
        }
    }

    pub fn choices(self, model: &EvaluateModel) -> impl Iterator<Item = (Option<&str>, &str)> {
        let leagues = if self == Self::League {
            model.leagues()
        } else {
            &[]
        };
        let options = model.options(self.key());
        leagues
            .iter()
            .map(|l| (Some(l.id.as_str()), l.text.as_str()))
            .chain(options.iter().map(|o| (o.id.as_deref(), o.text.as_str())))
            .chain(self.stat_choices(model))
            .chain(
                (self == Self::TradeLanguage)
                    .then_some(TradeLanguage::ALL)
                    .into_iter()
                    .flatten()
                    .map(|lang| (None, lang.label())),
            )
            .chain(
                model
                    .item()
                    .into_iter()
                    .filter(move |_| self == Self::Profiles)
                    .flat_map(|item| &item.profiles)
                    .map(|&profile| (None, model.profiles.label(profile))),
            )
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

impl Frame {
    fn placement(self, position: Option<(u32, u32)>, compact: bool) -> (f32, (u32, u32)) {
        let size = self.size;
        let logical_width = if compact { MAIN } else { MAIN + RAIL };
        let s = self
            .scale
            .min(size.0 as f32 / (logical_width + 24.))
            .min(size.1 as f32 / 640.);
        let width = (logical_width * s).round() as u32;
        let preferred = position.unwrap_or(((size.0.saturating_sub(width)) / 2, (32. * s) as u32));
        (
            s,
            (
                preferred.0.min(size.0.saturating_sub(width)),
                preferred.1.min(size.1.saturating_sub((640. * s) as u32)),
            ),
        )
    }
}

#[derive(Default)]
pub struct Interaction {
    pub show_xp: bool,
    pub show_mini: bool,
    pub show_tips: bool,
    pub recap_page: RecapPage,
    pub(crate) warning_settings: Option<Box<warning_settings::Editor>>,
    pub(crate) replies: Option<Box<crate::presentation::offers::replies::Editor>>,
    pub(crate) offer_layout: bool,
    pub(crate) offer_drag: Option<crate::presentation::offers::window::Drag>,
    pub corner_button: bool,
    pub(in crate::presentation) hud: quick::Hud,
    hud_motion: Option<quick::HudMotion>,
    pub(in crate::presentation) settings: Option<retinue_client::reload::Interaction>,
    pub(in crate::presentation) market: Option<Box<super::market::Market>>,
    pub(crate) profiles: Option<Box<profiles::Editor>>,
    pub(crate) notes: Option<Box<crate::presentation::notes::Notes>>,
    pub(crate) presets: Option<Box<crate::presentation::presets::Editor>>,
    pub(crate) keys: crate::domain::preferences::keys::Keys,
    pub(crate) keymap: Option<Box<keymap::Editor>>,
    pub(crate) radial: Option<Box<crate::presentation::radial::Wheel<Target>>>,
    pub(crate) notice: Option<(String, std::time::Instant)>,
    pub(in crate::presentation) recap: Option<crate::presentation::progress::Recap>,
    pub confirm_reset: bool,
    warning_limit: Option<f64>,
    pub hover: Option<Target>,
    pub focus: Option<Target>,
    pub selecting: bool,
    pub tooltip: bool,
    pub menu: Option<Menu>,
    pub menu_anchor: Option<Rect>,
    pub menu_scroll: usize,
    pub scroll: usize,
    pub listing_grab: Option<f64>,
    wheel: Option<(Target, f64)>,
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
    Wiki,
    Waystone,
    Finder,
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
            Node::Wiki => 19,
            Node::Waystone => 20,
            Node::Finder => 21,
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
    pub(crate) fn open_wheel<A>(
        &mut self,
        slots: Vec<crate::presentation::radial::Sector<A>>,
        route: fn(A) -> Target,
        hold: Option<retinue_ui::window_input::HeldShortcut>,
    ) {
        use crate::presentation::radial::{Sector, Wheel};
        if !slots.is_empty() {
            let slots = slots
                .into_iter()
                .map(|slot| Sector {
                    title: slot.title,
                    mark: slot.mark,
                    action: route(slot.action),
                })
                .collect();
            self.radial = Some(Box::new(Wheel::new(slots, hold)));
        }
    }
    pub(crate) fn has_modal(&self) -> bool {
        self.market.is_some()
            || self.profiles.is_some()
            || self.notes.is_some()
            || self.presets.is_some()
            || self.keymap.is_some()
    }

    fn item_offset(&self, rows: usize) -> usize {
        self.item_scroll.min(rows.saturating_sub(1))
    }

    pub fn waiting_for_hint(&self) -> bool {
        !self.tooltip && !matches!(self.hover, None | Some(Target::Listing(_)))
    }

    pub fn close_popup(&mut self) -> bool {
        let open = self.menu.is_some();
        if open {
            self.wheel = None;
        }
        self.menu = None;
        self.recap = None;
        self.recap_page = RecapPage::Summary;
        self.warning_settings = None;
        self.replies = None;
        self.offer_layout = false;
        if self.focus == Some(Target::ReplyField) {
            self.focus = None;
            self.selecting = false;
        }
        self.confirm_reset = false;
        self.warning_limit = None;
        self.menu_anchor = None;
        self.menu_scroll = 0;
        open
    }

    pub fn can_focus(&self, target: Target, model: &EvaluateModel) -> bool {
        if let Some(replies) = &self.replies {
            return replies.draft.is_some() && target == Target::ReplyField;
        }
        if let Some(presets) = &self.presets {
            return presets.draft.is_some() && matches!(target, Target::PresetField(_));
        }
        if let Some(notes) = &self.notes {
            return matches!(target, Target::NoteField(_))
                && notes.page == crate::presentation::notes::Page::Edit;
        }
        if let Some(editor) = &self.profiles {
            return target == Target::ProfileName && editor.current().custom();
        }
        match target {
            Target::TradeUrl => self
                .market
                .as_ref()
                .and_then(|m| m.links.as_ref())
                .is_some_and(|links| {
                    !links.sharing && links.preview.is_none() && links.pending.is_none()
                }),
            Target::MarketName => self
                .market
                .as_ref()
                .is_some_and(|m| m.name_action().is_some()),
            Target::LevelMinimum | Target::LevelMaximum => model.level.enabled,
            Target::Minimum(i) | Target::Maximum(i) => {
                model.filters.get(i).is_some_and(|f| f.enabled)
            }
            _ => target.is_market_field(model),
        }
    }

    pub fn focus_field(&mut self, target: Target, model: &EvaluateModel) -> bool {
        if !self.can_focus(target, model) {
            return false;
        }
        self.focus = Some(target);
        true
    }

    pub fn leave_panel(&mut self) {
        self.wheel = None;
        self.hover = None;
        self.focus = None;
        self.selecting = false;
        self.listing_grab = None;
        self.tooltip = false;
    }
}

pub struct PanelArtwork {
    pub currencies: std::collections::BTreeMap<String, crate::domain::currency::Icon>,
    ui: Rc<CachedFont>,
    ui_bold: Rc<CachedFont>,
    pub(in crate::presentation) ui_semibold: Rc<CachedFont>,
    item: Rc<CachedFont>,
    wrapped: Option<WrappedRows>,
    editor_bounds: Option<Rect>,
    artwork: Artwork,
    pub hits: Vec<Hit>,
    previous_hits: Vec<Hit>,
    input: Controls<(Target, usize)>,
    input_scale: f32,
    #[cfg(test)]
    input_publications: usize,
    pointer: (f64, f64),
    pub bounds: Rect,
    pub panel: Rect,
    pub item_rows: usize,
    pub visible_listings: usize,
    listing_bar: Option<results::ListingBar>,
    listing_actions: Vec<(Target, String)>,
    pub visible_options: usize,
    offer_window: Option<(crate::presentation::offers::List, usize, usize)>,
    offer_placement: Option<crate::presentation::offers::window::Placement>,
    pub note_scroll_max: usize,
    pub editor: LineEdit,
    pub preview_time: Option<u64>,
    scale: f32,
    animation: Damage,
    reveal: reveal::Reveal,
    prediction_since: Option<std::time::Instant>,
    budget_fill: (f32, bool),
    time: u64,
    age_deadline: Option<u64>,
}

impl PanelArtwork {
    pub fn scroll_rows(
        &self,
        input: &mut Interaction,
        model: &EvaluateModel,
        hit: Target,
        amount: f64,
    ) -> bool {
        let (owner, offset, max) = match hit {
            Target::Popup | Target::Option(_, _) => {
                let count = input.menu.map_or(0, |menu| menu.choices(model).count());
                (
                    Target::Popup,
                    &mut input.menu_scroll,
                    count.saturating_sub(self.visible_options),
                )
            }
            Target::Results
            | Target::ResultsScrollbar
            | Target::CopyPrice(_)
            | Target::ListingStats(_)
            | Target::ListingCurrency(_)
            | Target::ListingWant(_)
            | Target::TradeMethod(_)
            | Target::Listing(_) => {
                let Some(bar) = self.listing_bar else {
                    return false;
                };
                (Target::Results, &mut input.scroll, bar.max)
            }
            Target::ItemScroll
            | Target::HiddenMods
            | Target::Menu(Menu::Warning(_))
            | Target::Modifier(_)
            | Target::ReadOnlyModifier(_)
            | Target::Include(_) => (
                Target::ItemScroll,
                &mut input.item_scroll,
                self.item_rows.saturating_sub(1),
            ),
            _ => return false,
        };
        Self::wheel_offset(&mut input.wheel, owner, offset, max, amount)
    }

    fn wheel_offset(
        wheel: &mut Option<(Target, f64)>,
        owner: Target,
        offset: &mut usize,
        max: usize,
        amount: f64,
    ) -> bool {
        let remainder = wheel
            .filter(|(last, rest)| *last == owner && rest.signum() == amount.signum())
            .map_or(0., |(_, rest)| rest);
        let sum = remainder + amount;
        // Some wheels deliver one detent as many 1/120 steps.
        let rows = (sum + sum.signum() * 1e-9).trunc() as isize;
        let next = (*offset).min(max).saturating_add_signed(rows).min(max);
        *wheel = if (next == 0 && sum < 0.) || (next == max && sum > 0.) {
            None
        } else {
            Some((owner, sum - rows as f64))
        };
        std::mem::replace(offset, next) != next
    }

    pub fn pointer_regions(&self) -> Vec<Rect> {
        std::iter::once(self.panel)
            .chain(self.hits.iter().map(|hit| hit.rect))
            .filter(|rect| rect.width > 0 && rect.height > 0)
            .collect()
    }
    fn shield_popup(&mut self) {
        self.hits
            .extend(self.pointer_regions().into_iter().map(|rect| Hit {
                target: Target::DismissMenu,
                rect,
            }));
    }
}
impl PanelArtwork {
    pub(crate) fn new() -> Result<Self, String> {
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
        let editor = LineEdit::new(&ui).map_err(|e| e.to_string())?;
        Ok(Self {
            currencies: Default::default(),
            note_scroll_max: 0,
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
            wrapped: None,
            editor_bounds: None,
            artwork: Artwork::new()?,
            hits: Vec::new(),
            previous_hits: Vec::new(),
            input: Controls::default(),
            input_scale: 1.,
            #[cfg(test)]
            input_publications: 0,
            pointer: (0.0, 0.0),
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
            listing_actions: vec![],
            visible_options: 0,
            offer_window: None,
            offer_placement: None,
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
            .hit((x as f32 / self.input_scale, y as f32 / self.input_scale))
            .map(|id| id.0)
    }

    pub fn move_pointer(&mut self, x: f64, y: f64) -> Option<Target> {
        self.pointer = (x, y);
        self.input
            .move_pointer((x as f32 / self.input_scale, y as f32 / self.input_scale))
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
                    self.pointer.0 as f32 / self.input_scale,
                    self.pointer.1 as f32 / self.input_scale,
                ),
            )
            .activated
            .map(|id| id.0)
    }

    pub fn cancel_pointer(&mut self) {
        self.input.cancel();
    }
}
impl PanelArtwork {
    pub fn field_rect(&self, target: Target) -> Option<Rect> {
        self.hits
            .iter()
            .find(|h| h.target == target)
            .map(|h| h.rect.inset(px(3, self.scale)))
    }

    #[cfg(test)]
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

    pub fn has_animated_ink(&self) -> bool {
        self.animation != Damage::None
    }

    #[cfg(test)]
    pub fn animation_damage(&self) -> Damage {
        self.animation.clone()
    }

    pub fn budget_changed(&self, fill: (f32, bool)) -> bool {
        fill != self.budget_fill
    }

    pub fn advance_time(&mut self, now: u64) -> bool {
        if self.preview_time.is_some() || now == self.time {
            return false;
        }
        let changed = now < self.time || self.age_deadline.is_some_and(|deadline| now >= deadline);
        self.time = now;
        changed && self.age_deadline.is_some()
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
}
impl PanelArtwork {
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
                target if target.is_market_field(model) => Some(hit.target),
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
}
impl PanelArtwork {
    fn start_artwork(&mut self, scale: f32) {
        self.offer_window = None;
        self.offer_placement = None;
        std::mem::swap(&mut self.hits, &mut self.previous_hits);
        self.hits.clear();
        self.listing_actions.clear();
        self.panel = Rect::default();
        self.bounds = Rect::default();
        self.listing_bar = None;
        self.animation = Damage::None;
        self.age_deadline = None;
        self.editor_bounds = None;
        self.scale = scale;
        self.item_rows = 0;
    }

    // Product artwork consumes geometry; it does not publish a render or input frame.
    fn record_artwork(
        &mut self,
        render: Frame,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
        rows: &[Row],
        layout: &Layout,
        now: Option<std::time::Instant>,
    ) -> Result<LayeredDrawing, String> {
        let Frame {
            size, zoom, phase, ..
        } = render;
        let preview = results::ListingPreview::resolve(model, interaction, layout, s);
        self.prepare_artwork(layout, model, preview.as_ref(), s)?;
        self.start_artwork(s);
        self.item_rows = rows.len();
        let mut p = Recording::new(size);
        let main = layout.visible_bounds(Node::Main);
        self.panel = main;
        self.bounds = layout.visible_bounds(Node::Root);
        p.section(Key::new("evaluate.backdrop", 0), main);
        fill(&mut p, main, rgba(0, 0, 0, 217));
        let bar = layout.bounds(Node::Bar);
        let inspect = model.action == ItemAction::Inspect;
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
            if inspect && target == Target::Trade {
                continue;
            }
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
        if inspect {
            self.label(&mut p, title_area, "PoE2 - Inspect", 12.0 * s, MUTED, false);
        } else {
            let title_size = 12.0 * s;
            let prefix = if model.exchange_editor().is_some() {
                "PoE2 - Exchange "
            } else if model.finder.is_some() {
                "PoE2 - Market "
            } else {
                "PoE2 - Evaluate "
            };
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
        }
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

        let fallback = Item {
            base: if inspect {
                "Item inspection"
            } else {
                "Item evaluation"
            }
            .into(),
            rarity: "Normal".into(),
            ..Item::default()
        };
        let item_data = model.item().unwrap_or(&fallback);
        if let Some(finder) = &model.finder {
            let area = layout.bounds(Node::Finder);
            p.section(Key::new("market.finder", 0), area);
            self.paint_finder(&mut p, area, finder, model, interaction, s);
        } else {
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
            let rarity = item_data.rarity.as_str();
            self.paint_item_header(&mut p, header, item_data, &item_data.name, s);

            let item = layout.bounds(Node::Item);
            p.section(Key::new("evaluate.item", 0), item);
            if !inspect
                && !item_data.selecting_variant()
                && rows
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
            let item_scroll = interaction.item_offset(rows.len());
            for (index, row) in rows.iter().enumerate().skip(item_scroll) {
                let Some(mut r) = layout.find_bounds(Node::Row(index)) else {
                    break;
                };
                shown += 1;
                if let Some(Target::Variant(first)) = row.query {
                    for (column, name) in item_data.variants.iter().skip(first).take(3).enumerate()
                    {
                        let bounds = cell(r, column as f32 / 3., (column + 1) as f32 / 3.);
                        self.button(
                            &mut p,
                            bounds,
                            Target::Variant(first + column),
                            name,
                            interaction,
                            s,
                        );
                    }
                    continue;
                }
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
                if inspect {
                    if item_data.waystone_catalog.is_some()
                        && let Some(index) = row.modifier
                    {
                        self.paint_waystone_modifier(&mut p, r, row, index, model, interaction, s);
                    } else {
                        self.paint_item_row(&mut p, r, row, rarity, false, s);
                    }
                    continue;
                }
                if row.query == Some(Target::HiddenMods) {
                    self.hits.push(Hit {
                        target: Target::HiddenMods,
                        rect: r,
                    });
                    let color = if interaction.hover == row.query {
                        INK
                    } else {
                        MUTED
                    };
                    self.label(&mut p, r, &row.lines[0], 12.0 * s, color, false);
                    continue;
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
                            selected =
                                model.level.enabled || interaction.hover == Some(Target::Level);
                            for (offset, target, value, hint) in [
                                (0, Target::LevelMinimum, &model.level.min, "Min"),
                                (1, Target::LevelMaximum, &model.level.max, "Max"),
                            ] {
                                let field = Rect {
                                    x: rail.x + px(offset * 59, s),
                                    width: px(56, s),
                                    ..rail
                                };
                                self.text_field(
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
                        if item_data.exchange_id.is_none() {
                            self.hits.push(Hit {
                                target: Target::Modifier(mod_index),
                                rect: r,
                            });
                        }
                        selected = interaction.hover == Some(Target::Modifier(mod_index))
                            || filter.enabled;
                        let field_y = r.y + (r.height.saturating_sub(px(20, s))) / 2;
                        if modifier.min.is_some() && item_data.exchange_id.is_none() {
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
                            self.text_field(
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
            if item_scroll > 0 || shown < rows.len() {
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
                            + (track.height - height) * item_scroll as u32
                                / rows.len().saturating_sub(shown).max(1) as u32,
                        height,
                        ..track
                    },
                    MUTED,
                );
            }
            if let Some(profiles) = layout.find_bounds(Node::Profiles) {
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
                        text_width(&self.ui, model.profiles.label(*profile), 14.0 * s).ceil() as u32
                            + px(24, s)
                    })
                    .collect();
                if widths.iter().sum::<u32>() + px(13 * segments.len() as u32, s) > profiles.width {
                    self.choice_button(
                        &mut p,
                        Rect {
                            y: profiles.y + px(ITEM_SEPARATOR, s),
                            height: px(24, s),
                            ..profiles
                        },
                        Menu::Profiles,
                        model,
                        interaction,
                        s,
                    );
                } else {
                    // Each reference label has a -11px leading and 24px trailing margin.
                    let mut x = (profiles.x
                        + profiles.width.saturating_sub(
                            widths.iter().sum::<u32>() + px(13 * segments.len() as u32, s),
                        ) / 2)
                        .saturating_sub(px(11, s));
                    for (&profile, width) in segments.iter().zip(widths) {
                        let target = Target::Profile(profile);
                        let label = model.profiles.label(profile);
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
                }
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
        if let Some(wiki) = layout.find_bounds(Node::Wiki) {
            if let Some(summary) = layout.find_bounds(Node::Waystone) {
                self.paint_waystone_summary(&mut p, summary, model, s);
            }
            self.paint_wiki(&mut p, wiki, model, interaction, s);
        } else {
            self.paint_trade_disclosure(&mut p, layout, model, interaction, s, phase);
        }
        p.section(Key::new("evaluate.popups", 0), self.bounds);
        if let Some(preview) = preview {
            self.paint_listing_preview(&mut p, layout, model, preview);
        }
        self.paint_menu(&mut p, model, interaction, bar, size, s, zoom);
        if interaction.tooltip {
            if let Some(target) = interaction.hover {
                let price_hint;
                let roll_hint;
                let hint = match target {
                    Target::ScaleDown => Some("Zoom out"),
                    Target::ScaleUp => Some("Zoom in"),
                    Target::Close => Some("Close (Escape)"),
                    Target::Wiki => Some("Open the PoE2 Wiki"),
                    Target::Trade | Target::TradeLink => Some("Open trade search in browser"),
                    Target::Modifier(index) => {
                        roll_hint = item_data
                            .modifiers
                            .get(index)
                            .and_then(item_text::roll_hint);
                        roll_hint.as_deref()
                    }
                    Target::ReadOnlyModifier(index) => {
                        Some(match item_data.modifiers[index].resolution.as_deref() {
                            Some("ambiguous") => "This modifier has conflicting trade mappings",
                            Some("unsupported_filter") => {
                                "This modifier needs an unsupported filter type"
                            }
                            _ => "No matching trade filter for this modifier",
                        })
                    }
                    Target::EstimateInfo => Some("Show or hide price factors"),
                    Target::Variant(index) => item_data.variants.get(index).map(String::as_str),
                    Target::EstimateAmount if model.exchange_id().is_some() => {
                        Some("Exchange history over the last 7 days")
                    }
                    Target::EstimateAmount => {
                        Some("Estimated asking price; not a guaranteed sale price")
                    }
                    Target::RateBudget => Some(if self.budget_fill.1 {
                        "Trade requests are cooling down. Wait before searching again."
                    } else {
                        "Trade request usage. A full bar requires a short cooldown."
                    }),
                    Target::ListingStats(_) => Some("Add this item's stats as a group"),
                    Target::CopyPrice(_) => Some("Copy price for a trade note"),
                    Target::ListingWant(slot) => {
                        results::visible_listing(model, interaction, layout, s, slot).and_then(
                            |row| model.exchange_editor().map(|editor| editor.name(&row.base)),
                        )
                    }
                    Target::ListingCurrency(slot) => {
                        price_hint = results::visible_listing(model, interaction, layout, s, slot)
                            .map(|row| self.price_hint(model, row));
                        price_hint.as_deref()
                    }
                    Target::TradeMethod(slot) => {
                        results::visible_listing(model, interaction, layout, s, slot).and_then(
                            |row| match row.trade_type.as_str() {
                                "secure" => Some("Instant Buyout"),
                                "whisper" => Some("In Person Trade"),
                                _ => None,
                            },
                        )
                    }
                    Target::Menu(Menu::Settings) => Some("Settings"),
                    Target::Menu(Menu::Warning(_)) => {
                        Some("Set a warning for this Waystone modifier")
                    }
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
                    let height = px(26, s);
                    let below = hit.rect.y + hit.rect.height + px(3, s);
                    let rect = Rect {
                        x: hit.rect.x.min(self.bounds.x + self.bounds.width - width),
                        y: if below + height <= self.bounds.y + self.bounds.height {
                            below
                        } else {
                            hit.rect.y.saturating_sub(height + px(3, s))
                        },
                        width,
                        height,
                    };
                    fill(&mut p, rect, PANEL);
                    frame(&mut p, rect, BORDER, 1);
                    self.label(&mut p, rect, hint, 12.0 * s, INK, false);
                }
            }
        }
        let clip = now.and_then(|now| {
            let stage = (
                model.item().is_some(),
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
        Ok(p.finish().with_clip(clip))
    }
}
impl PanelArtwork {
    fn publish_hits(&mut self, s: f32) {
        self.input_scale = s;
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
}
impl PanelArtwork {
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
            if model
                .evaluation
                .as_ref()
                .is_some_and(|e| e.item.selecting_variant())
            {
                self.label(p, footer, "Select Item", 14.0 * s, INK, false);
            } else {
                self.paint_unlisted_footer(p, footer, s);
            }
        }
    }

    fn paint_wiki(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
    ) {
        let enabled = model.inspection.is_some();
        if enabled {
            self.hits.push(Hit {
                target: Target::Wiki,
                rect,
            });
        }
        Self::action_frame(
            p,
            rect,
            s,
            interaction.hover == Some(Target::Wiki),
            model.loading,
            !enabled,
        );
        let text = if model.loading {
            "Reading item..."
        } else {
            "Wiki"
        };
        let width = text_width(&self.ui_bold, text, 14.0 * s).ceil() as u32;
        p.draw_text_vertically_centered(
            &self.ui_bold,
            TextLine::new(
                rect.x + rect.width.saturating_sub(width) / 2,
                rect.y,
                rect.height,
            ),
            14.0 * s,
            text,
            if enabled { ACCENT } else { MUTED },
        );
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

    fn action_frame(
        p: &mut Canvas,
        rect: Rect,
        s: f32,
        hovered: bool,
        loading: bool,
        disabled: bool,
    ) {
        let background = if hovered || loading {
            rgba(35, 34, 29, 255)
        } else {
            rgba(22, 21, 18, 255)
        };
        let mut inner_border = if loading {
            ACCENT
        } else {
            rgba(118, 109, 78, 255)
        };
        let border = if !loading && disabled {
            rgba(50, 49, 46, 255)
        } else {
            inner_border
        };
        inner_border[3] = 102;
        for (r, radius, color) in [
            (rect, 4, border),
            (rect.inset(u(s)), 3, background),
            (rect.inset(px(5, s)), 2, inner_border),
            (rect.inset(px(6, s)), 1, background),
        ] {
            p.fill_rounded_rect(r.x, r.y, r.width, r.height, px(radius, s), color);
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
            if model.finder.as_ref().is_some_and(|f| f.choosing()) {
                self.button(
                    p,
                    search,
                    Target::BackToSearch,
                    "Back to search",
                    interaction,
                    s,
                );
                return;
            }
            let hovered =
                !unavailable && cooldown == 0 && interaction.hover == Some(Target::Search);
            let highlighted = hovered || model.loading;
            let disabled = unavailable || cooldown > 0;
            Self::action_frame(p, search, s, hovered, model.loading, disabled);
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
                if model.catalog().is_some()
                    && model
                        .finder
                        .as_ref()
                        .is_some_and(|f| f.selected().is_some())
                    && model.results.is_none()
                {
                    "Loading...".into()
                } else if model.evaluation.is_some() || model.catalog().is_some() {
                    "Searching...".into()
                } else if model.finder.is_some() {
                    "Loading catalog...".into()
                } else {
                    "Reading item...".into()
                }
            } else if model.evaluation.is_none() && model.catalog().is_none() {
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
                } else if model.adding_listing() {
                    "Loading stats...".to_owned()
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
                let url = "pathofexile2.com/trade";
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
            if let Some(filters) = layout.find_bounds(Node::ResultFilters) {
                let count = if model.exchange_id().is_some() { 1 } else { 3 };
                let step = 408 / count;
                for (i, menu) in [Menu::Currency, Menu::Status, Menu::Indexed]
                    .into_iter()
                    .take(count as usize)
                    .enumerate()
                {
                    let rect = Rect {
                        x: filters.x + px(i as u32 * step, s),
                        width: px(step - 8, s),
                        height: px(32, s),
                        ..filters
                    };
                    self.choice_button(p, rect, menu, model, interaction, s);
                }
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
        let mut label = rect;
        if menu == Menu::Currency
            && model.exchange_id().is_some()
            && let Some(id) = model.quote.as_deref().filter(|id| self.price_icon(id, s))
        {
            let size = px(20, s);
            self.currency_icon(
                p,
                id,
                Rect {
                    x: rect.x + px(8, s),
                    y: rect.y + rect.height.saturating_sub(size) / 2,
                    width: size,
                    height: size,
                },
                s,
            );
            label.x += px(30, s);
            label.width = label.width.saturating_sub(px(30, s));
        }
        self.label(
            p,
            Rect {
                width: label.width.saturating_sub(px(18, s)),
                ..label
            },
            menu.label(model),
            if rect.height >= px(28, s) {
                14.0 * s
            } else {
                12.0 * s
            },
            MUTED,
            true,
        );
        Self::menu_chevron(p, rect, s);
    }

    fn menu_chevron(p: &mut Canvas, rect: Rect, s: f32) {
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
        let anchor_menu = if matches!(menu, Menu::Session | Menu::Offers | Menu::Waystones) {
            Menu::Settings
        } else {
            menu
        };
        let anchor = self
            .hits
            .iter()
            .find(|h| h.target == Target::Menu(anchor_menu))
            .map(|h| h.rect)
            .or(interaction.menu_anchor)
            .unwrap_or(bar);
        let width = if matches!(menu, Menu::Warning(_)) {
            anchor.width
        } else if menu == Menu::Session {
            px(recap::WIDTH, s)
        } else if menu == Menu::Offers {
            px(offers::WIDTH, s)
        } else if menu == Menu::Waystones {
            px(warning_settings::WIDTH, s)
        } else if menu == Menu::Settings {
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
        let rows = if let Menu::Warning(index) = menu {
            if interaction.warning_limit(model, index).is_some() {
                4
            } else {
                2
            }
        } else if menu == Menu::Session {
            recap::ROWS
        } else if menu == Menu::Offers {
            offers::ROWS
        } else if menu == Menu::Waystones {
            warning_settings::ROWS
        } else if menu == Menu::Settings {
            let existing = if model.action == ItemAction::Inspect || model.finder.is_some() {
                1
            } else if model.exchange_id().is_some() {
                3
            } else {
                6
            };
            existing + quick::GENERAL_ROWS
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
        if let Menu::Warning(index) = menu {
            self.paint_warning_menu(p, rect, model, interaction, index, s);
        } else if menu == Menu::Session {
            self.paint_recap(p, rect, interaction, model, s);
        } else if menu == Menu::Offers {
            self.paint_offers(p, rect, interaction, &model.offers, s);
        } else if menu == Menu::Waystones {
            self.paint_warning_settings(p, rect, interaction, s);
        } else if menu == Menu::Settings {
            let row = Rect {
                x: rect.x + px(6, s),
                y: rect.y + px(4, s),
                width: rect.width - px(12, s),
                height: px(30, s),
            };
            self.paint_general_settings(
                p,
                row,
                (rows - quick::GENERAL_ROWS) as u32,
                model,
                interaction,
                s,
                zoom,
            );
            if model.action == ItemAction::Inspect || model.finder.is_some() {
                return;
            }
            for (i, sub) in [Menu::Status, Menu::Currency, Menu::Indexed]
                .into_iter()
                .filter(|&menu| menu != Menu::Indexed || model.exchange_id().is_none())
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
            if model.exchange_id().is_some() {
                return;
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
            self.paint_choices(p, rect, menu, model, interaction, s);
        }
    }

    fn paint_choices(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        menu: Menu,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
    ) {
        self.visible_options = ((rect.height.saturating_sub(px(8, s)) as f32 / (30.0 * s)) + 0.01)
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
            let selected = text == menu.label(model);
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

    fn text_field(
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
        let Some(item) = model.item() else {
            self.wrapped = None;
            return Rc::default();
        };
        if let Some(wrapped) = &self.wrapped
            && wrapped.matches(model)
            && wrapped.scale == s
        {
            return wrapped.rows.clone();
        }
        let hidden: Vec<_> = hidden_modifiers(model).collect();
        let rows: Rc<[Row]> = self
            .item_rows_for(item, s, model.action, &hidden, model.show_hidden)
            .into();
        self.wrapped = Some(WrappedRows {
            hidden,
            expanded: model.show_hidden,
            evaluation: model.evaluation.as_ref().map(std::sync::Arc::downgrade),
            inspection: model.inspection.as_ref().map(std::sync::Arc::downgrade),
            scale: s,
            rows: rows.clone(),
        });
        rows
    }

    fn rows_for_item(&self, item: &Item, s: f32) -> Vec<Row> {
        let mut rows = self.item_rows_for(item, s, ItemAction::Evaluate, &[], false);
        // Listing requirements belong with level, before the separate property group.
        if let Some(at) = rows.iter().position(Row::is_requirement) {
            let mut requirement = rows.remove(at);
            let first = rows
                .iter()
                .take_while(|row| {
                    matches!(row.query, Some(Target::Menu(Menu::Rarity) | Target::Level))
                })
                .count();
            requirement.separator = false;
            if let Some(row) = rows.get_mut(first) {
                row.separator = true;
            }
            rows.insert(first, requirement);
        }
        rows
    }

    fn item_rows_for(
        &self,
        item: &Item,
        s: f32,
        action: ItemAction,
        hidden: &[usize],
        expanded: bool,
    ) -> Vec<Row> {
        if item.selecting_variant() {
            return (0..item.variants.len())
                .step_by(3)
                .map(|first| Row {
                    style: Default::default(),
                    lines: Vec::new(),
                    modifier: None,
                    separator: false,
                    query: Some(Target::Variant(first)),
                })
                .collect();
        }
        let mut rows = Vec::new();
        if matches!(item.rarity.as_str(), "Normal" | "Magic" | "Rare") {
            rows.push(Row {
                style: Default::default(),
                lines: vec![format!("Item Rarity: {}", item.rarity)],
                modifier: None,
                separator: false,
                query: Some(Target::Menu(Menu::Rarity)),
            });
        }
        if let Some(level) = item.item_level {
            rows.push(Row {
                style: Default::default(),
                lines: vec![format!("Item Level: {level}")],
                modifier: None,
                separator: false,
                query: Some(Target::Level),
            });
        }
        for property in &item.properties {
            rows.push(self.property_row(&property.text, &property.spans, false, None, s));
        }
        let waystone = action == ItemAction::Inspect && item.waystone_catalog.is_some();
        let mut collapsed = hidden.iter().copied().peekable();
        for (i, m) in item.modifiers.iter().enumerate() {
            if !expanded && collapsed.next_if_eq(&i).is_some() {
                continue;
            }
            if waystone {
                self.append_waystone_row(&mut rows, item, i, s);
                continue;
            }
            if m.section == "property" {
                let stock;
                let text = if let Some(count) = item.stack_size
                    && m.id.as_deref() == Some("stock")
                {
                    stock = format!("{}: {count}", m.text);
                    &stock
                } else {
                    &m.text
                };
                rows.push(self.property_row(text, &[], m.augmented, Some(i), s));
                continue;
            }
            let style = item_text::ItemStyle::modifier(m);
            let mut text = if action == ItemAction::Evaluate && m.supported {
                item_text::concise_roll(&m.text)
            } else {
                m.text.clone()
            };
            if action == ItemAction::Inspect
                && let Some(tier) = &m.tier_info
                && let Some(best) = tier.max.filter(|&best| best < tier.current)
            {
                text.push_str(&format!("  [Best T{best}]"));
            }
            let inset = if style.tier.is_some() { 42. } else { 16. };
            rows.push(Row {
                style,
                lines: wrap(
                    &self.item,
                    &text,
                    ITEM_TEXT_SIZE * s,
                    ((CONTENT - inset * 2.) * s) as u32,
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
        if !hidden.is_empty() {
            let label = if expanded {
                "Collapse Hidden Mods".to_owned()
            } else {
                format!(
                    "Show {} Hidden Mod{}",
                    hidden.len(),
                    if hidden.len() == 1 { "" } else { "s" }
                )
            };
            rows.push(Row {
                style: Default::default(),
                lines: vec![label],
                modifier: None,
                separator: false,
                query: Some(Target::HiddenMods),
            });
        }
        for (index, condition) in item.conditions.iter().enumerate() {
            rows.push(Row {
                style: Default::default(),
                lines: vec![condition.text.clone()],
                modifier: None,
                separator: index == 0,
                query: Some(Target::Condition(index)),
            });
        }
        rows
    }
}
impl PanelArtwork {
    fn describe(
        &self,
        size: (u32, u32),
        origin: (u32, u32),
        s: f32,
        rows: &[Row],
        scroll: usize,
        two_titles: bool,
        model: &EvaluateModel,
    ) -> EvaluateView {
        let header_height = if let Some(finder) = &model.finder {
            market::form_height(finder)
        } else if two_titles {
            54.0
        } else {
            34.0
        };
        let inspect = model.action == ItemAction::Inspect;
        let budget = !inspect && model.budget.visible();
        let waystone = inspect && model.item().is_some_and(|i| i.waystone_catalog.is_some());
        let results =
            model.results.is_some() && !model.finder.as_ref().is_some_and(|f| f.choosing());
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
        let extra = if budget { 11.0 } else { 0.0 }
            + if waystone { 24.0 + SECTION_GAP } else { 0.0 }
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
        let profiles = model
            .evaluation
            .as_ref()
            .is_some_and(|e| !e.item.selecting_variant() && !e.item.profiles.is_empty());
        let chrome = 28.0 + 24.0 + if profiles { 41.0 } else { 0.0 };
        let padding = if profiles { 6.0 } else { 13.0 };
        let intrinsic = rows.iter().map(|r| r.height() * s).sum::<f32>() + padding * s;
        // Keep room for a normal table, then let it take the space the item did not use.
        let room = (size.1.saturating_sub(origin.1) as f32).min(size.1 as f32 * 0.95)
            - (chrome + extra + header_height) * s;
        let controls = if model.finder.is_some() {
            STATUS_HEIGHT + 2.0 * SECTION_GAP
        } else {
            STATUS_HEIGHT + FILTER_HEIGHT + 3.0 * SECTION_GAP
        };
        let viewport = [40.0 + SECTION_GAP, controls + 300.0].map(|reserved| {
            if model.finder.is_some() {
                return 0.0;
            }
            let available = room - reserved * s;
            let limit = if inspect {
                available.max(90.0 * s)
            } else {
                available.clamp(90.0 * s, 390.0 * s)
            };
            intrinsic.min(limit).max(33.0 * s)
        });
        let table = (room - viewport[1] - controls * s).clamp(64.0 * s, 576.0 * s);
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
        EvaluateView {
            scale: s,
            origin,
            rows: visible,
            viewport,
            listings: table - TABLE_HEADER * s,
            header: header_height * s,
            profiles,
            estimate: estimate_height * s,
            error: error_height * s,
            expanded: results,
            market: model.finder.is_some(),
            inspect,
            waystone,
            budget,
            unlisted: model
                .evaluation
                .as_ref()
                .is_some_and(|e| e.item.trade_unavailable.is_some() || e.item.selecting_variant()),
        }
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

fn hidden_modifiers(model: &EvaluateModel) -> impl Iterator<Item = usize> + '_ {
    model
        .evaluation
        .iter()
        .flat_map(|e| &e.item.modifiers)
        .zip(&model.filters)
        .enumerate()
        .filter_map(|(i, (m, f))| (m.hidden && !f.enabled).then_some(i))
}

struct WrappedRows {
    hidden: Vec<usize>,
    expanded: bool,
    evaluation: Option<std::sync::Weak<Evaluation>>,
    inspection: Option<std::sync::Weak<Inspection>>,
    scale: f32,
    rows: Rc<[Row]>,
}

impl WrappedRows {
    fn matches(&self, model: &EvaluateModel) -> bool {
        if self.expanded != model.show_hidden
            || !hidden_modifiers(model).eq(self.hidden.iter().copied())
        {
            return false;
        }
        match model.action {
            ItemAction::Evaluate => self
                .evaluation
                .as_ref()
                .zip(model.evaluation.as_ref())
                .is_some_and(|(saved, current)| saved.as_ptr() == std::sync::Arc::as_ptr(current)),
            ItemAction::Inspect => self
                .inspection
                .as_ref()
                .zip(model.inspection.as_ref())
                .is_some_and(|(saved, current)| saved.as_ptr() == std::sync::Arc::as_ptr(current)),
        }
    }
}

struct Row {
    style: item_text::ItemStyle,
    lines: Vec<String>,
    modifier: Option<usize>,
    separator: bool,
    query: Option<Target>,
}
impl Row {
    fn is_requirement(&self) -> bool {
        self.modifier.is_none()
            && self
                .lines
                .first()
                .is_some_and(|text| text.starts_with("Requires "))
    }

    fn height(&self) -> f32 {
        if matches!(self.query, Some(Target::Variant(_))) {
            return 38.0;
        }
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
    use super::fixture::PanelFixture;
    use super::*;

    #[test]
    fn settings_and_shortcuts_have_reachable_targets_at_high_zoom() {
        use crate::domain::preferences::keys::{Chord, Shortcut};
        let mut panel = PanelFixture::new().unwrap();
        let model = EvaluateModel::default();
        let frame = Frame {
            size: (1280, 720),
            scale: 2.,
            zoom: 2.,
            phase: 0.,
        };
        let mut input = Interaction::default();
        input.open_settings(&Default::default());
        panel.present(frame, &model, &input).unwrap();
        let toggle = panel.field_rect(Target::ToggleTips).unwrap();
        assert_eq!(
            panel.hit((toggle.x + 5) as f64, (toggle.y + 5) as f64),
            Some(Target::ToggleTips)
        );
        assert!(
            panel
                .field_rect(Target::Keymap(keymap::Action::Open))
                .is_some()
        );
        input.keymap = Some(Box::default());
        panel.present(frame, &model, &input).unwrap();
        for page in [
            keymap::Page::General,
            keymap::Page::Offers,
            keymap::Page::Chat,
        ] {
            let tab = Target::Keymap(keymap::Action::Show(page));
            let r = panel.field_rect(tab).unwrap();
            assert_eq!(
                panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                Some(tab)
            );
            input.keymap.as_mut().unwrap().page = page;
            panel.present(frame, &model, &input).unwrap();
            for &key in page.keys() {
                let target = Target::Keymap(keymap::Action::Listen(key));
                let r = panel.field_rect(target).unwrap();
                assert_eq!(
                    panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
            }
        }
        input.keymap = None;
        let book = crate::domain::presets::Presets::default();
        input
            .keys
            .assign(Shortcut::Inspect, Chord::function(7), &book)
            .unwrap();
        let mut editor = crate::presentation::presets::Editor::open(
            &Default::default(),
            &book,
            crate::domain::presets::Kind::Command,
        )
        .unwrap();
        use crate::presentation::presets::Action;
        editor.act(Action::New, |_| Ok(())).unwrap();
        input.presets = Some(Box::new(editor));
        panel.present(frame, &model, &input).unwrap();
        assert!(
            panel
                .field_rect(Target::Preset(Action::Key(Some(7))))
                .is_none()
        );
        assert!(
            panel
                .field_rect(Target::Preset(Action::Key(Some(8))))
                .is_some()
        );
    }

    #[test]
    fn presets_fit_at_capacity_and_only_the_editor_has_pointer_targets() {
        use crate::{
            domain::presets::{Entry, Kind, Presets},
            presentation::presets::{Action, Editor, Field},
        };
        let mut panel = PanelFixture::new().unwrap();
        let model = EvaluateModel::default();
        let book = Presets {
            stash: vec![
                Entry {
                    name: "Waystone".into(),
                    text: "waystone".into(),
                    key: None
                };
                10
            ],
            ..Default::default()
        };
        for (size, scale) in [((640, 640), 1.5), ((1280, 720), 1.25), ((1920, 1080), 2.)] {
            let frame = Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.,
            };
            let mut input = Interaction::default();
            input.open_settings(&Default::default());
            for target in [
                Target::Preset(Action::Open(Kind::Stash)),
                Target::Preset(Action::Copy(9)),
                Target::PresetField(Field::Text),
                Target::Preset(Action::Save),
            ] {
                panel.present(frame, &model, &input).unwrap();
                let r = panel.field_rect(target).unwrap();
                assert!(r.x + r.width <= size.0 && r.y + r.height <= size.1);
                assert_eq!(
                    panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
                match target {
                    Target::Preset(Action::Open(kind)) => {
                        input.presets = Editor::open(&Default::default(), &book, kind).map(Box::new)
                    }
                    Target::Preset(Action::Copy(i)) => input
                        .presets
                        .as_mut()
                        .unwrap()
                        .act(Action::Edit(i), |_| Ok(()))
                        .unwrap(),
                    _ => {}
                }
            }
            input.open_wheel(
                input.presets.as_ref().unwrap().sectors(),
                Target::Preset,
                None,
            );
            panel.present(frame, &model, &input).unwrap();
            assert!(panel.hits.is_empty());
            assert_eq!(
                input.radial.as_ref().unwrap().slots[9].action,
                Target::Preset(Action::Copy(9))
            );
        }
    }

    #[test]
    fn notes_have_stable_targets_and_scroll_independently_of_results() {
        use crate::{
            domain::notes::{Book, Note},
            presentation::notes::{Action, Field, Notes},
        };
        let mut panel = PanelFixture::new().unwrap();
        let model = EvaluateModel::default();
        let (tx, _) = tokio::sync::mpsc::channel(1);
        for (size, scale) in [((640, 640), 1.5), ((1280, 720), 1.25), ((1920, 1080), 2.)] {
            let frame = Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.,
            };
            let book = Book {
                notes: vec![Note {
                    title: "Checklist".into(),
                    lines: vec!["- First step".into(); 100],
                    ..Default::default()
                }],
            };
            let mut input = Interaction {
                notes: Notes::open(&Default::default(), Ok(book.into()), true).map(Box::new),
                ..Default::default()
            };
            for (action, target) in [
                (Action::Open, Target::Note(Action::Show(0))),
                (Action::Show(0), Target::Note(Action::Edit)),
                (Action::Edit, Target::NoteField(Field::Line(1))),
                (Action::Preview, Target::Note(Action::Back)),
            ] {
                input.notes.as_mut().unwrap().act(action, &tx).unwrap();
                panel.present(frame, &model, &input).unwrap();
                assert!(
                    panel.bounds.x + panel.bounds.width <= size.0
                        && panel.bounds.y + panel.bounds.height <= size.1
                );
                let r = panel.field_rect(target).unwrap();
                assert_eq!(
                    panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
                if action != Action::Open {
                    assert!(panel.scroll_notes(&mut input, 1.));
                    assert_eq!(input.notes.as_ref().unwrap().scroll, 1);
                    assert_eq!(input.scroll, 0);
                }
            }
            input.open_wheel(input.notes.as_ref().unwrap().sectors(), Target::Note, None);
            panel.present(frame, &model, &input).unwrap();
            assert!(panel.hits.is_empty());
        }
    }

    #[test]
    fn item_miss_notice_does_not_intercept_input_or_survive_a_focus_change() {
        use crate::domain::trade::ItemMiss;
        let mut view = PanelFixture::new().unwrap();
        let mut input = Interaction::default();
        let model = EvaluateModel::default();
        let frame = Frame {
            size: (1024, 640),
            scale: 2.,
            zoom: 2.,
            phase: 0.,
        };
        input.item_notice(ItemMiss::Empty);
        let until = input.notice.as_ref().unwrap().1;
        view.present(frame, &model, &input).unwrap();
        assert!(view.pointer_regions().is_empty());
        assert!(!input.expire_notice(until - std::time::Duration::from_millis(1), true));
        assert!(input.expire_notice(until, true));

        input.update_hud(Hud {
            mini: Some(crate::presentation::progress::Mini::Summary(
                crate::presentation::progress::Recap::preview().session,
            )),
            ..Default::default()
        });
        view.present(frame, &model, &input).unwrap();
        let mini = view.bounds;
        input.item_notice(ItemMiss::Unrecognized);
        view.present(frame, &model, &input).unwrap();
        assert!(view.pointer_regions().is_empty());
        assert!(view.bounds.y + view.bounds.height > mini.y + mini.height);
        assert!(view.bounds.y + view.bounds.height <= frame.size.1);
        assert!(input.expire_notice(std::time::Instant::now(), false));
        assert!(input.notice.is_none());
    }

    #[test]
    fn trade_wheel_keeps_the_keyboard_recipient_when_scrolling_offscreen() {
        use crate::domain::preferences::keys::Shortcut;
        use crate::presentation::offers::{Action, Command, Inbox};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        let id = model.offers.focused().unwrap().id;
        let target = Target::Offer(Action::Copy(id, Command::Invite));
        let mut input = Interaction::default();
        input.update_hud(Hud {
            offers: true,
            ..Default::default()
        });
        let frame = Frame {
            size: (1280, 720),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(target).is_some());
        assert!(!view.scroll_offers(&mut input, &mut model.offers, -0.25));
        assert!(view.scroll_offers(&mut input, &mut model.offers, -0.75));
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(target).is_none());
        assert_eq!(
            model.offers.shortcut(Shortcut::TradeInvite),
            Some(Action::Copy(id, Command::Invite))
        );
        assert!(view.scroll_offers(&mut input, &mut model.offers, 1.));
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(target).is_some());
    }

    #[test]
    fn stash_marker_does_not_grab_the_game_grid_or_move_with_overlay_zoom() {
        use crate::presentation::offers::{Action, Command, Inbox};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        model.offers.stash_open = true;
        let id = model.offers.focused().unwrap().id;
        model.offers.act(Action::Locate(id));
        let mut input = Interaction::default();
        input.update_hud(Hud {
            offers: true,
            ..Default::default()
        });
        for scale in [1., 1.25, 2.] {
            let frame = Frame {
                size: (1920, 1080),
                scale,
                zoom: scale,
                phase: 0.,
            };
            view.present(frame, &model, &input).unwrap();
            assert_eq!(view.bounds.x, 333);
            assert!(!view.pointer_regions().iter().any(|r| r.x < 600));
            assert_eq!(view.hit(333., 224.), None);
            for action in [
                Action::Locate(id),
                Action::Quad(id),
                Action::Folder(id),
                Action::Copy(id, Command::StashItem),
                Action::Copy(id, Command::StashType),
            ] {
                let target = Target::Offer(action);
                let r = view.field_rect(target).unwrap();
                assert_eq!(
                    view.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
            }
        }
    }

    #[test]
    fn trade_replies_follow_the_hovered_offer_and_stay_inside_the_viewport() {
        use crate::domain::offers::replies::{Group, LIMIT};
        use crate::presentation::offers::{Action, Command, Inbox, replies};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        for i in 0..LIMIT {
            model
                .offers
                .replies
                .set(Group::Incoming, i, &format!("Reply {i} to {{trader}}"))
                .unwrap();
        }
        let id = model.offers.latest().unwrap().id;
        let copy = |command| Target::Offer(Action::Copy(id, command));
        let whisper = copy(Command::Reply);
        for (size, scale) in [((1920, 1080), 1.), ((1280, 720), 1.25), ((740, 530), 2.)] {
            let frame = Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.,
            };
            for hud in [true, false] {
                let mut input = Interaction::default();
                if hud {
                    input.hud.offers = true;
                } else {
                    assert!(input.open_settings(&Default::default()));
                    input.menu = Some(Menu::Offers);
                }
                view.present(frame, &model, &input).unwrap();
                let anchor = view.field_rect(whisper).unwrap();
                input.hover = view.move_pointer(
                    (anchor.x + anchor.width / 2) as f64,
                    (anchor.y + anchor.height / 2) as f64,
                );
                assert_eq!(input.hover, Some(whisper));
                view.present(frame, &model, &input).unwrap();
                for i in [0, LIMIT - 1] {
                    let choice = copy(Command::Custom(i));
                    let r = view.field_rect(choice).unwrap();
                    assert!(r.x + r.width <= size.0 && r.y + r.height <= size.1);
                    input.hover =
                        view.move_pointer((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64);
                    assert_eq!(input.hover, Some(choice));
                    view.present(frame, &model, &input).unwrap();
                }
                input.hover = None;
                view.present(frame, &model, &input).unwrap();
                assert!(view.field_rect(copy(Command::Custom(0))).is_none());
                if !hud {
                    let mut editor = replies::Editor::default();
                    editor
                        .act(replies::Action::Edit(0), &mut model.offers.replies, |_| {
                            Ok(())
                        })
                        .unwrap();
                    input.replies = Some(Box::new(editor));
                    view.present(frame, &model, &input).unwrap();
                    assert!(input.focus_field(Target::ReplyField, &model));
                    assert!(view.field_rect(Target::ReplyField).is_some());
                    assert!(view.field_rect(whisper).is_none());
                    input.close_popup();
                    assert!(input.focus.is_none() && input.replies.is_none());
                }
            }
        }
    }

    #[test]
    fn trade_window_tracks_its_own_caption_and_releases_the_reload_hold() {
        use crate::presentation::offers::{Action, Inbox, window::Change};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        let frame = Frame {
            size: (1920, 1080),
            scale: 1.25,
            zoom: 1.25,
            phase: 0.,
        };
        let mut input = Interaction::default();
        input.update_hud(Hud {
            offers: true,
            gear: true,
            ..Default::default()
        });
        let gate = retinue_client::reload::Gate::default();
        let stop = std::sync::atomic::AtomicBool::new(false);
        view.present(frame, &model, &input).unwrap();
        let caption = Target::Offer(Action::Drag);
        let from = view.field_rect(caption).unwrap();
        let pos = ((from.x + 8) as f64, (from.y + 8) as f64);
        assert_eq!(view.hit(pos.0, pos.1), Some(caption));
        view.grab_offer_window(&mut input, pos, &gate);
        gate.request();
        assert!(!gate.quiesce_if_idle(true, &stop));
        let drag = input.offer_drag.as_mut().unwrap();
        assert!(!drag.update(pos.0, pos.1));
        assert!(drag.update(pos.0 - 100., pos.1 + 75.));
        view.present(frame, &model, &input).unwrap();
        let to = view.field_rect(caption).unwrap();
        assert_eq!((to.x, to.y), (from.x - 100, from.y + 75));
        assert_eq!(model.offers.options.window.position, None);
        assert_eq!(input.position, None);
        let position = input.offer_drag.take().unwrap().pending.unwrap();
        assert!(gate.quiesce_if_idle(true, &stop));
        Change::Move(position).apply(&mut model.offers.options.window);
        view.present(frame, &model, &input).unwrap();
        assert_eq!(view.field_rect(caption), Some(to));
        Change::Pin.apply(&mut model.offers.options.window);
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(caption).is_none());
        assert!(
            view.field_rect(Target::Offer(Action::Window(Change::Pin)))
                .is_some()
        );
        Change::Move([0, 0]).apply(&mut model.offers.options.window);
        assert_eq!(model.offers.options.window.position, Some(position));
        Change::ResetPosition.apply(&mut model.offers.options.window);
        assert_eq!(model.offers.options.window.position, None);
    }

    #[test]
    fn compact_bottom_up_trade_offers_preserve_actions_and_hit_regions() {
        use crate::presentation::offers::{Action, Command, Inbox, window::Change};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        let id = model.offers.focused().unwrap().id;
        let mut input = Interaction::default();
        input.update_hud(Hud {
            offers: true,
            ..Default::default()
        });
        let invite = Target::Offer(Action::Copy(id, Command::Invite));
        let frame = Frame {
            size: (1280, 720),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        model.offers.options.window.bottom_up = true;
        view.present(frame, &model, &input).unwrap();
        let normal = view.bounds;
        assert_eq!(normal.y + normal.height, frame.size.1);
        assert_eq!(view.offer_window.unwrap().2, 1);
        assert!(view.field_rect(invite).is_some());
        assert!(view.scroll_offers(&mut input, &mut model.offers, 1.));
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(invite).is_none());
        assert!(view.scroll_offers(&mut input, &mut model.offers, -1.));
        Change::Compact.apply(&mut model.offers.options.window);
        view.present(frame, &model, &input).unwrap();
        // Two compact offers fit in the same 30% budget as one regular offer.
        assert_eq!(view.offer_window.unwrap().2, 0);
        assert!(view.bounds.height <= frame.size.1 * 3 / 10);
        for scale in [1., 1.25, 2.] {
            let frame = Frame {
                scale,
                zoom: scale,
                ..frame
            };
            for stash_open in [false, true] {
                model.offers.stash_open = stash_open;
                view.present(frame, &model, &input).unwrap();
                let r = view.field_rect(invite).unwrap();
                assert_eq!(
                    view.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(invite)
                );
                assert_eq!(view.bounds.y + view.bounds.height, frame.size.1);
                assert_eq!(
                    view.hit((view.bounds.x + 2) as f64, (frame.size.1 - 2) as f64),
                    Some(Target::Offer(Action::Fold))
                );
                let title = view.field_rect(Target::Offer(Action::Drag)).unwrap();
                assert!(r.y + r.height <= title.y);
            }
        }
        model.offers.reset();
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(Target::Offer(Action::Manage)).is_some());
        assert!(view.field_rect(invite).is_none());
        assert!(!view.scroll_offers(&mut input, &mut model.offers, 1.));
    }

    #[test]
    fn trade_alert_claims_only_its_own_rectangle_and_only_opening_it_holds_reload() {
        use crate::presentation::offers::{Action, Command, Inbox};
        let mut view = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.offers = Inbox::preview();
        let id = model.offers.latest().unwrap().id;
        for scale in [1., 1.25, 2.] {
            let frame = Frame {
                size: (1280, 720),
                scale,
                zoom: scale,
                phase: 0.,
            };
            let mut input = Interaction::default();
            input.update_hud(Hud {
                offers: true,
                ..Default::default()
            });
            view.present(frame, &model, &input).unwrap();
            let target = Target::Offer(Action::Open(id));
            assert!(
                view.pointer_regions()
                    .iter()
                    .all(|r| r.intersection(view.bounds) == *r)
            );
            assert_eq!(
                view.hit(view.bounds.x as f64 + 1., view.bounds.y as f64 + 1.),
                Some(Target::Offer(Action::Fold))
            );
            assert_eq!(view.hit(frame.size.0 as f64 - 1., 5.), None);
            assert!(view.field_rect(target).is_some());
            let copy = Target::Offer(Action::Copy(id, Command::Invite));
            assert!(view.field_rect(copy).is_some());
            model.offers.town = false;
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(copy).is_none());
            assert!(view.field_rect(target).is_some());
            model.offers.town = true;
            assert!(input.settings.is_none());
            let gate = retinue_client::reload::Gate::default();
            let stop = std::sync::atomic::AtomicBool::new(false);
            assert!(input.open_settings(&gate));
            gate.request();
            assert!(!gate.quiesce_if_idle(true, &stop));
            input.menu = Some(Menu::Offers);
            assert!(!input.hud.visible());
            view.present(frame, &model, &input).unwrap();
            for action in [
                Action::Toggle,
                Action::TogglePartyCopy,
                Action::Dismiss(id),
                Action::Copy(id, Command::Invite),
            ] {
                let target = Target::Offer(action);
                let r = view.field_rect(target).unwrap();
                assert!(r.x + r.width <= frame.size.0 && r.y + r.height <= frame.size.1);
                assert_eq!(
                    view.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
            }
            model.offers.act(Action::Finish(id));
            model.offers.act(Action::Select(id));
            view.present(frame, &model, &input).unwrap();
            let copy_party = Target::Offer(Action::Copy(id, Command::Party));
            let r = view.field_rect(copy_party).unwrap();
            assert_eq!(
                view.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                Some(copy_party)
            );
            assert!(view.field_rect(copy).is_none());
            model.offers = Inbox::preview();
            drop(input);
            assert!(gate.quiesce_if_idle(true, &stop));
        }
    }

    #[test]
    fn shortcut_tips_only_claim_the_close_button() {
        use crate::domain::preferences::tips::Tip;
        use crate::presentation::tutorial::Hint;

        let mut panel = PanelFixture::new().unwrap();
        let mut input = Interaction::default();
        let model = EvaluateModel::default();
        for (size, scale) in [
            ((720, 540), 2.),
            ((1920, 1080), 1.),
            ((2560, 1440), 1.25),
            ((3840, 1440), 2.),
        ] {
            for tip in [
                Tip::Inventory,
                Tip::Market,
                Tip::Waystone,
                Tip::Price,
                Tip::Dps,
            ] {
                input.update_hud(Hud {
                    tip: Some(Hint::new(tip, Default::default())),
                    ..Default::default()
                });
                assert!(input.hud.visible());
                panel
                    .present(
                        Frame {
                            size,
                            scale,
                            zoom: scale,
                            phase: 0.,
                        },
                        &model,
                        &input,
                    )
                    .unwrap();
                let side = px(28, panel.scale);
                let button = Rect {
                    x: panel.bounds.x + panel.bounds.width - side,
                    y: panel.bounds.y,
                    width: side,
                    height: side,
                };
                assert_eq!(panel.pointer_regions(), [button]);
                assert_eq!(
                    panel.hit(f64::from(button.x + 1), f64::from(button.y + 1)),
                    Some(Target::DismissTip(tip))
                );
                let b = panel.bounds;
                assert_eq!(
                    panel.hit(f64::from(b.x + 5), f64::from(b.y + b.height / 2)),
                    None
                );
                assert!(b.x + b.width <= size.0 && b.y + b.height <= size.1);
            }
        }
    }

    #[test]
    fn automatic_recaps_are_bounded_and_never_claim_input() {
        use crate::presentation::offers::{Action, Inbox};
        use crate::presentation::progress::{Mini, Recap};
        let mut inbox = Inbox::preview();
        inbox.act(Action::Finish(inbox.latest().unwrap().id));
        let mut panel = PanelFixture::new().unwrap();
        let mut input = Interaction::default();
        let model = EvaluateModel::default();
        for size in [(720, 540), (1920, 1080), (3440, 1440)] {
            for hud in [
                Hud {
                    mini: Recap::preview().activity.map(Mini::Areas),
                    ..Default::default()
                },
                Hud {
                    mini: inbox.finished.clone().map(Mini::Trades),
                    ..Default::default()
                },
                Hud {
                    afk_full: Some(Recap::preview()),
                    ..Default::default()
                },
                Hud {
                    mini: Some(Mini::Summary(Recap::preview().session)),
                    closing: Some(2),
                    ..Default::default()
                },
            ] {
                assert!(hud.visible());
                input.update_hud(hud);
                panel
                    .present(
                        Frame {
                            size,
                            scale: 2.,
                            zoom: 2.,
                            phase: 0.,
                        },
                        &model,
                        &input,
                    )
                    .unwrap();
                assert!(panel.pointer_regions().is_empty());
                assert!(panel.bounds.width > 0 && panel.bounds.x + panel.bounds.width <= size.0);
                assert!(panel.bounds.height > 0 && panel.bounds.y + panel.bounds.height <= size.1);
            }
        }
    }

    #[test]
    fn market_notices_are_click_through_at_all_scales() {
        let mut panel = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.live = crate::presentation::live_search::Alerts::preview();
        let mut input = Interaction::default();
        assert!(input.update_hud(Hud {
            listings: true,
            ..Default::default()
        }));
        for scale in [0.75, 1., 1.25, 2.] {
            let frame = Frame {
                size: (1920, 1080),
                scale,
                zoom: scale,
                phase: 0.,
            };
            panel.present(frame, &model, &input).unwrap();
            assert!(panel.pointer_regions().is_empty());
            assert!(panel.bounds.x > 960 && panel.bounds.width > 0);
            assert!(panel.bounds.y + panel.bounds.height <= 756);
        }
    }

    #[test]
    fn focus_cuts_hud_fades_and_restores_settled_ink() {
        use crate::presentation::progress::Line;
        use std::time::{Duration, Instant};

        let mut panel = PanelFixture::new().unwrap();
        let model = EvaluateModel::default();
        let frame = Frame {
            size: (1920, 1080),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        let mut input = Interaction::default();
        let start = Instant::now();
        let mut sample = |ms, focused: bool, inventory: bool| {
            let now = start + Duration::from_millis(ms);
            let show = focused && !inventory;
            let hud = Hud {
                line: show.then(Line::preview),
                gear: show,
                ..Default::default()
            };
            input.update_game_hud(hud, focused, now);
            if !input.hud_visible() {
                assert!(input.hud_deadline().is_none());
                return None;
            }
            panel.present_at(frame, &model, &input, Some(now)).unwrap();
            let opacity = panel
                .scene()
                .sources()
                .filter(|(key, _)| matches!(key.namespace, "poe.progress" | "poe.launcher"))
                .map(|(_, source)| source.opacity)
                .collect::<Vec<_>>();
            assert_eq!(opacity.len(), 2);
            assert_eq!(opacity[0], opacity[1]);
            Some((
                opacity[0],
                panel.pointer_regions().len(),
                input.hud_deadline().is_some(),
            ))
        };
        let settled = Some((255, 1, false));
        assert_eq!(sample(0, true, false), settled);
        assert_eq!(sample(10, true, true), Some((255, 0, true)));
        assert!(matches!(sample(70, true, true), Some((1..=254, 0, true))));
        assert_eq!(sample(80, false, true), None);
        assert_eq!(sample(90, true, false), settled);
        assert_eq!(sample(100, true, true), Some((255, 0, true)));
        assert_eq!(sample(260, true, true), None);
        sample(270, true, false);
        assert!(matches!(sample(330, true, false), Some((1..=254, 1, true))));
        assert_eq!(sample(340, false, false), None);
        assert_eq!(sample(350, true, false), settled);
    }

    #[test]
    fn hud_fades_in_place_without_reviving_departing_hits() {
        use crate::presentation::progress::Line;
        use std::time::{Duration, Instant};

        let mut panel = PanelFixture::new().unwrap();
        let mut model = EvaluateModel::default();
        model.live = crate::presentation::live_search::Alerts::preview();
        let frame = Frame {
            size: (1920, 1080),
            scale: 1.25,
            zoom: 1.25,
            phase: 0.,
        };
        let start = Instant::now();
        let mut input = Interaction::default();
        // A listing keeps the surface mapped even while Inventory hides the HUD.
        let mut sample = |ms, show: bool| {
            let now = start + Duration::from_millis(ms);
            input.update_game_hud(
                Hud {
                    line: show.then(Line::preview),
                    gear: show,
                    listings: true,
                    ..Default::default()
                },
                true,
                now,
            );
            panel.present_at(frame, &model, &input, Some(now)).unwrap();
            assert_eq!(panel.pointer_regions().len(), usize::from(show));
            let ink = panel
                .scene()
                .sources()
                .filter(|(key, _)| matches!(key.namespace, "poe.progress" | "poe.launcher"))
                .map(|(k, s)| (k, s.coverage, s.opacity))
                .collect::<Vec<_>>();
            (ink, input.hud_deadline().is_some())
        };
        let (initial, moving) = sample(0, true);
        assert!(!moving && initial.len() == 2 && initial.iter().all(|s| s.2 == 255));
        assert!(sample(10, false).1);
        let (early, _) = sample(40, false);
        let (late, _) = sample(90, false);
        assert_eq!((early.len(), late.len()), (2, 2));
        for (a, b) in early.iter().zip(&late) {
            assert_eq!((a.0, a.1), (b.0, b.1));
            assert!(255 > a.2 && a.2 > b.2 && b.2 > 0);
        }
        assert_eq!(sample(90, true).0, late);
        assert_eq!(sample(260, true), (initial, false));
        assert!(sample(270, false).1);
        assert_eq!(sample(430, false), (vec![], false));
    }

    #[test]
    fn hud_only_claims_the_corner_button_and_only_settings_blocks_reload() {
        use crate::presentation::progress::Line;
        use retinue_client::reload::Gate;
        use std::sync::atomic::AtomicBool;

        let mut panel = PanelFixture::new().unwrap();
        let model = EvaluateModel::default();
        for scale in [1., 1.2, 2.] {
            let frame = Frame {
                size: (1920, 1080),
                scale,
                zoom: scale,
                phase: 0.,
            };
            let mut input = Interaction::default();
            let gate = Gate::default();
            let stop = AtomicBool::new(false);
            assert!(input.update_hud(Hud {
                line: Some(Line::preview()),
                ..Default::default()
            }));
            panel.present(frame, &model, &input).unwrap();
            assert!(panel.pointer_regions().is_empty());
            assert!(input.update_hud(Hud {
                line: Some(Line::preview()),
                mini: Some(crate::presentation::progress::Mini::Summary(
                    crate::presentation::progress::Recap::preview().session
                )),
                gear: true,
                ..Default::default()
            }));
            assert!(!input.update_hud(Hud {
                line: Some(Line::preview()),
                mini: Some(crate::presentation::progress::Mini::Summary(
                    crate::presentation::progress::Recap::preview().session
                )),
                gear: true,
                ..Default::default()
            }));
            panel.present(frame, &model, &input).unwrap();
            let gear = Rect {
                x: 1920 - px(28, scale) - px(8, scale),
                y: px(8, scale),
                width: px(28, scale),
                height: px(28, scale),
            };
            assert_eq!(panel.pointer_regions(), [gear]);
            assert_eq!(
                panel.hit(gear.x as f64 + 1., gear.y as f64 + 1.),
                Some(Target::OpenSettings)
            );
            assert_eq!(panel.hit(gear.x as f64 - 1., gear.y as f64 + 1.), None);
            assert_eq!(panel.hit(960., 1050.), None);
            assert!(gear.x > 1800 && gear.y < 20);
            assert!(input.update_hud(Hud {
                mini: Some(crate::presentation::progress::Mini::Summary(
                    crate::presentation::progress::Recap::preview().session
                )),
                ..Default::default()
            }));
            panel.present(frame, &model, &input).unwrap();
            assert!(panel.pointer_regions().is_empty());
            assert!(input.open_settings(&gate));
            assert!(!input.hud.visible());
            gate.request();
            assert!(!gate.quiesce_if_idle(true, &stop));
            panel.present(frame, &model, &input).unwrap();
            for target in [
                Target::ToggleCorner,
                Target::ToggleXp,
                Target::ScaleUp,
                Target::Menu(Menu::Session),
                Target::Menu(Menu::Waystones),
                Target::Menu(Menu::TradeLanguage),
                Target::Note(crate::presentation::notes::Action::Open),
                Target::Close,
            ] {
                let r = panel.field_rect(target).unwrap();
                assert!(r.y + r.height <= panel.bounds.y + panel.bounds.height);
            }
            assert!(panel.field_rect(Target::Search).is_none());
            input.menu = Some(Menu::Waystones);
            input.warning_settings = Some(Box::new(warning_settings::Editor::new(
                &model.waystone_warnings,
            )));
            panel.present(frame, &model, &input).unwrap();
            for target in [
                Target::WarningSettings(warning_settings::Action::Toggle(0)),
                Target::WarningSettings(warning_settings::Action::Save),
                Target::Menu(Menu::Settings),
            ] {
                let r = panel.field_rect(target).unwrap();
                assert!(r.y + r.height <= panel.bounds.y + panel.bounds.height);
                assert_eq!(panel.hit((r.x + 1) as f64, (r.y + 1) as f64), Some(target));
            }
            input.close_popup();
            assert!(input.warning_settings.is_none());
            input.menu = Some(Menu::TradeLanguage);
            panel.present(frame, &model, &input).unwrap();
            for index in 0..TradeLanguage::ALL.len() {
                let target = Target::Option(Menu::TradeLanguage, index);
                let r = panel.field_rect(target).unwrap();
                assert!(r.y + r.height <= panel.bounds.y + panel.bounds.height);
                assert_eq!(panel.hit((r.x + 1) as f64, (r.y + 1) as f64), Some(target));
            }
            input = Interaction::default();
            input.update_hud(Hud {
                gear: true,
                ..Default::default()
            });
            panel.present(frame, &model, &input).unwrap();
            assert_eq!(panel.pointer_regions(), [gear]);
            assert!(gate.quiesce_if_idle(true, &stop));
            assert!(!input.open_settings(&gate));
        }
    }

    #[test]
    fn market_picker_scrolls_on_the_first_whole_step_and_selects_the_visible_row() {
        use crate::data::evaluation::{MarketCatalog, MarketItem};
        let gate = Default::default();
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        let evaluation = model.evaluation.clone().unwrap();
        for scale in [1., 1.2, 2.] {
            let id = model.begin_market(&gate).unwrap();
            model.catalog_loaded(
                id,
                MarketCatalog {
                    currencies: vec![],
                    stats: (0..10)
                        .map(|i| crate::data::evaluation::MarketStat {
                            id: format!("explicit.stat_{i}"),
                            text: format!("# to Life {i}"),
                            numeric: i != 1,
                            options: vec![],
                        })
                        .collect(),
                    league: evaluation.league.clone(),
                    leagues: evaluation.leagues.clone(),
                    search_options: evaluation.search_options.clone(),
                    items: (0..10)
                        .map(|i| MarketItem {
                            base: format!("Cap {i}"),
                            name: Some("Goldrim".into()),
                        })
                        .collect(),
                },
            );
            let finder = model.finder.as_mut().unwrap();
            finder.text = "gold".into();
            finder.edited();
            let mut input = Interaction::default();
            let frame = Frame {
                size: (1280, 720),
                scale,
                zoom: scale,
                phase: 0.,
            };
            view.present(frame, &model, &input).unwrap();
            let r = view.field_rect(Target::Suggestion(1)).unwrap();
            let finder = model.finder.as_mut().unwrap();
            for _ in 0..119 {
                assert!(!view.scroll_suggestions(&mut input, finder, 1, 1. / 120.));
            }
            assert!(view.scroll_suggestions(&mut input, finder, 1, 1. / 120.));
            view.present(frame, &model, &input).unwrap();
            assert_eq!(view.field_rect(Target::Suggestion(2)), Some(r));
            let finder = model.finder.as_mut().unwrap();
            assert!(finder.select(finder.cursor));
            assert_eq!(finder.selected().unwrap().base, "Cap 2");
            finder.max_price = "5".into();
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::Suggestion(2)).is_none());
            assert!(view.field_rect(Target::MaxPrice).is_some());
            assert!(view.field_rect(Target::Search).is_some());
            assert!(view.field_rect(Target::AddStat).is_some());
            assert!(model.finder.as_mut().unwrap().open_stats());
            input.hover = None;
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::Search).is_none());
            assert!(view.field_rect(Target::BackToSearch).is_some());
            assert!(input.focus_field(Target::StatName, &model));
            let finder = model.finder.as_mut().unwrap();
            assert!(view.scroll_suggestions(&mut input, finder, 0, 1.));
            assert!(finder.select(finder.cursor));
            assert!(!finder.groups.current().filters[0].stat.numeric);
            input.focus = None;
            assert!(finder.open_stats());
            assert!(finder.select(0));
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::StatMin(0)).is_none());
            assert!(view.field_rect(Target::RemoveStat(0)).is_some());
            assert!(input.focus_field(Target::StatMin(1), &model));
            assert_eq!(
                view.next_field(input.focus, false, &model),
                Some(Target::StatMax(1))
            );
            let finder = model.finder.as_mut().unwrap();
            for _ in 0..2 {
                assert!(finder.open_stats());
                assert!(finder.select(0));
            }
            input.focus = None;
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::StatPage(0)).is_some());
            assert!(view.field_rect(Target::RemoveStat(3)).is_some());
            assert!(model.finder.as_mut().unwrap().remove_stat(3));
            let groups = &mut model.finder.as_mut().unwrap().groups;
            assert_eq!(groups.page, 0);
            assert!(
                groups
                    .current_mut()
                    .set_mode(crate::presentation::evaluate::evaluate_model::GroupMode::Count)
            );
            groups.current_mut().filters[1].disabled = true;
            view.present(frame, &model, &input).unwrap();
            assert!(!input.focus_field(Target::StatMin(1), &model));
            for action in [
                Target::Menu(Menu::GroupMode),
                Target::GroupMin,
                Target::GroupMax,
                Target::AddGroup,
                Target::ToggleStat(1),
                Target::LevelMinimum,
                Target::Search,
            ] {
                let rect = view
                    .field_rect(action)
                    .unwrap_or_else(|| panic!("Missing {action:?}"));
                assert!(
                    rect.y + rect.height <= frame.size.1,
                    "{action:?} exceeds viewport at {scale}"
                );
            }
            assert!(model.finder.as_mut().unwrap().groups.add());
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::StatGroup(0)).is_some());
            assert!(view.field_rect(Target::RemoveGroup).is_some());
        }
    }

    #[test]
    fn exchange_switches_input_and_sort_targets_with_the_current_selection() {
        use crate::data::evaluation::{
            CatalogChoice, Listing, ListingSort, MarketCatalog, Results,
        };
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        let eval = model.evaluation.clone().unwrap();
        let gate = Default::default();
        for scale in [1., 1.2, 2.] {
            let mut input = Interaction::default();
            let frame = Frame {
                size: (1280, 720),
                scale,
                zoom: scale,
                phase: 0.,
            };
            let id = model.begin_exchange(&gate).unwrap();
            let mut currencies = vec![CatalogChoice {
                id: "exalted".into(),
                text: "Exalted Orb".into(),
            }];
            currencies.extend((0..12).map(|i| CatalogChoice {
                id: format!("currency{i}"),
                text: format!("Orb {i}"),
            }));
            model.catalog_loaded(
                id,
                MarketCatalog {
                    currencies,
                    stats: vec![],
                    items: vec![],
                    league: eval.league.clone(),
                    leagues: eval.leagues.clone(),
                    search_options: eval.search_options.clone(),
                },
            );
            view.present(frame, &model, &input).unwrap();
            for target in [
                Target::ExchangeSide(Side::Have),
                Target::ExchangeSide(Side::Want),
                Target::StockMin,
                Target::StockMax,
                Target::GroupBySeller,
                Target::ExchangeSwap,
            ] {
                assert!(view.field_rect(target).is_some(), "{target:?} at {scale}");
            }
            assert!(input.can_focus(Target::StockMin, &model));
            model.finder.as_mut().unwrap().pick_side(Some(Side::Want));
            assert!(input.can_focus(Target::ItemName, &model));
            assert!(!input.can_focus(Target::StockMin, &model));
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::BackToSearch).is_some());
            let r = view.field_rect(Target::Suggestion(0)).unwrap();
            assert!(view.scroll_suggestions(&mut input, model.finder.as_mut().unwrap(), 1, 1.));
            view.present(frame, &model, &input).unwrap();
            assert_eq!(view.field_rect(Target::Suggestion(1)), Some(r));
            for single in [true, false] {
                model.toggle_exchange_choice(1);
                model.finder.as_mut().unwrap().pick_side(None);
                model.searched(
                    model.generation,
                    Results {
                        total: 1,
                        returned: 1,
                        listings: vec![Listing {
                            currency: "exalted".into(),
                            base: "currency1".into(),
                            amount: 3.,
                            lot: Some(1.),
                            stock: Some(5),
                            ..Default::default()
                        }],
                        ..Default::default()
                    },
                );
                view.present(frame, &model, &input).unwrap();
                assert!(view.field_rect(Target::ListingCurrency(0)).is_some());
                assert!(view.field_rect(Target::ListingWant(0)).is_some());
                for sort in [ListingSort::Price, ListingSort::Stock] {
                    assert_eq!(view.field_rect(Target::Sort(sort)).is_some(), single);
                }
                model.finder.as_mut().unwrap().pick_side(Some(Side::Want));
                view.present(frame, &model, &input).unwrap();
                assert!(view.field_rect(Target::BackToSearch).is_some());
                assert!(view.field_rect(Target::ListingWant(0)).is_none());
                model.finder.as_mut().unwrap().pick_side(None);
                view.present(frame, &model, &input).unwrap();
                assert!(view.field_rect(Target::ListingWant(0)).is_some());
                model.finder.as_mut().unwrap().pick_side(Some(Side::Want));
            }
        }
    }

    #[test]
    fn market_only_exposes_listing_stat_actions_for_current_rows_with_ids() {
        use crate::data::evaluation::{Listing, MarketCatalog, MarketItem, Results};
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        let eval = model.evaluation.clone().unwrap();
        let id = model.begin_market(&Default::default()).unwrap();
        model.catalog_loaded(
            id,
            MarketCatalog {
                currencies: vec![],
                league: eval.league.clone(),
                leagues: eval.leagues.clone(),
                search_options: eval.search_options.clone(),
                items: vec![MarketItem {
                    base: "Gold Ring".into(),
                    name: None,
                }],
                stats: vec![],
            },
        );
        let finder = model.finder.as_mut().unwrap();
        finder.text = "Gold".into();
        finder.edited();
        assert!(finder.select(0));
        let listings = (0..50)
            .map(|i| Listing {
                id: i.to_string(),
                stat_ids: if i == 0 {
                    vec![]
                } else {
                    vec!["explicit.life".into()]
                },
                ..Default::default()
            })
            .collect();
        model.searched(
            id,
            Results {
                listings,
                total: 50,
                returned: 50,
                ..Default::default()
            },
        );
        let mut input = Interaction::default();
        let frame = Frame {
            size: (1280, 720),
            scale: 1.25,
            zoom: 1.25,
            phase: 0.,
        };
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(Target::ListingStats(0)).is_none());
        let r = view.field_rect(Target::ListingStats(1)).unwrap();
        assert!(view.scroll_rows(&mut input, &model, Target::ListingStats(1), 1.));
        view.present(frame, &model, &input).unwrap();
        assert_eq!(view.field_rect(Target::ListingStats(2)), Some(r));
        model.refresh_results();
        view.present(frame, &model, &input).unwrap();
        assert!(view.field_rect(Target::ListingStats(2)).is_none());
    }

    #[test]
    fn market_takes_over_input_without_requiring_item_focus() {
        use crate::presentation::evaluate::market::{Action, Folder, Market};
        let gate = retinue_client::reload::Gate::default();
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------".into();
        model.visible = true;
        let saved =
            crate::presentation::evaluate::evaluate_model::saved::SavedSearch::capture(&model)
                .unwrap();
        let mut input = Interaction::default();
        let mut market = Market::empty(&gate, Default::default()).unwrap();
        market.library.entries = vec![saved; 7];
        market.library.folders = (0..7).map(|i| format!("Folder {i}")).collect();
        market.library.entries[6].folder = Some("Folder 6".into());
        input.market = Some(Box::new(market));
        for scale in [1., 1.2, 2.] {
            let frame = Frame {
                size: (1280, 720),
                scale,
                zoom: scale,
                phase: 0.,
            };
            view.present(frame, &model, &input).unwrap();
            assert!(view.field_rect(Target::Market(Action::Run(5))).is_some());
            assert!(view.field_rect(Target::Market(Action::Live(5))).is_some());
            assert!(view.field_rect(Target::Market(Action::Alerts)).is_some());
            assert!(view.field_rect(Target::Market(Action::NewSearch)).is_some());
            assert!(view.field_rect(Target::Market(Action::Exchange)).is_some());
            assert!(view.field_rect(Target::Market(Action::Run(6))).is_none());
            assert!(view.field_rect(Target::Market(Action::Next)).is_some());
            assert!(view.field_rect(Target::Search).is_none());
            assert!(
                view.field_rect(Target::Market(Action::SaveCurrent))
                    .is_some()
            );
            input
                .market
                .as_mut()
                .unwrap()
                .act(Action::Edit(1), &model)
                .unwrap();
            view.present(frame, &model, &input).unwrap();
            assert!(input.focus_field(Target::MarketName, &model));
            view.begin_edit(Target::MarketName, "New name", true);
            view.present(frame, &model, &input).unwrap();
            assert_eq!(view.editor.selected_text().as_deref(), Some("New name"));
            input.leave_panel();
            assert!(input.market.as_mut().unwrap().back());
            let mut act = |input: &mut Interaction, action| {
                input.market.as_mut().unwrap().act(action, &model).unwrap();
                view.present(frame, &model, input).unwrap();
                view.hits.iter().map(|hit| hit.target).collect::<Vec<_>>()
            };
            let links = act(&mut input, Action::Links);
            assert!(links.contains(&Target::TradeUrl));
            assert!(links.contains(&Target::Market(Action::ImportLink)));
            assert!(!links.contains(&Target::Market(Action::ExportLink)));
            assert!(!links.contains(&Target::Market(Action::Run(0))));
            assert!(act(&mut input, Action::Back).contains(&Target::Market(Action::Links)));
            let folders = act(&mut input, Action::Folders);
            assert!(folders.contains(&Target::Market(Action::Next)));
            assert!(!folders.contains(&Target::Market(Action::Run(0))));
            let next = act(&mut input, Action::Next);
            let choose = Action::Choose(Folder::Named(6));
            assert!(next.contains(&Target::Market(choose)));
            let filtered = act(&mut input, choose);
            assert!(filtered.contains(&Target::Market(Action::Run(6))));
            assert!(filtered.contains(&Target::Market(Action::Live(6))));
            assert!(!filtered.contains(&Target::Market(Action::Live(0))));
            assert!(!filtered.contains(&Target::Market(Action::Run(0))));
            act(&mut input, Action::Folders);
            let create = act(&mut input, Action::NewFolder);
            assert!(create.contains(&Target::MarketName));
            assert!(input.focus_field(Target::MarketName, &model));
            input.leave_panel();
            act(&mut input, Action::Back);
            act(&mut input, Action::Choose(Folder::All));
        }
        model.dismiss();
        let frame = Frame {
            size: (1280, 720),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        view.present(frame, &model, &input).unwrap();
        assert!(
            view.field_rect(Target::Market(Action::SaveCurrent))
                .is_none()
        );
        assert!(view.field_rect(Target::Market(Action::Run(0))).is_some());
    }

    #[test]
    fn market_folder_run_after_reopen_replays_the_clicked_search() {
        use crate::data::evaluation::{MarketCatalog, MarketItem};
        use crate::presentation::evaluate::market::{Action, Folder, Market};
        use retinue_ui::input::Button;

        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let gate = retinue_client::reload::Gate::default();
        let mut input = Interaction::default();
        input.market = Market::open_at(&gate, path.clone()).map(Box::new);
        let mut view = PanelFixture::new().unwrap();
        let frame = Frame {
            size: (1920, 1080),
            scale: 1.25,
            zoom: 1.25,
            phase: 0.,
        };
        let mut click = |input: &mut Interaction, model: &EvaluateModel, action| {
            view.present(frame, model, input).unwrap();
            let rect = view.field_rect(Target::Market(action)).unwrap();
            let center = (
                (rect.x + rect.width / 2) as f64,
                (rect.y + rect.height / 2) as f64,
            );
            let target = view.pointer(PointerPhase::Down(Button::Primary), Some(center));
            view.pointer(PointerPhase::Up(Button::Primary), None);
            assert_eq!(target, Some(Target::Market(action)));
            input.market.as_mut().unwrap().act(action, model).unwrap()
        };

        let mut model = fixture();
        model.visible = true;
        model.text = "Rarity: Rare\nDread Loop\nSapphire Ring\n--------".into();
        model.filters[1].enabled = true;
        model.filters[1].min = "42".into();
        model.filters[1].max = "59".into();
        let evaluation = (**model.evaluation.as_ref().unwrap()).clone();
        click(&mut input, &model, Action::SaveCurrent);
        let original = model.search().unwrap();
        model.dismiss();

        let catalog = MarketCatalog {
            currencies: vec![],
            stats: vec![],
            items: vec![MarketItem {
                name: None,
                base: "Gold Ring".into(),
            }],
            leagues: evaluation.leagues.clone(),
            league: evaluation.league.clone(),
            search_options: evaluation.search_options.clone(),
        };
        let id = model.begin_market(&gate).unwrap();
        assert!(model.catalog_loaded(id, catalog.clone()));
        let finder = model.finder.as_mut().unwrap();
        finder.text = "Gold".into();
        finder.edited();
        assert!(finder.select(0));
        finder.max_price = "5".into();
        click(&mut input, &model, Action::SaveCurrent);
        let priced = model.search().unwrap();
        model.dismiss();

        // The Evaluate search is now second in storage but first in its folder.
        click(&mut input, &model, Action::Edit(1));
        click(&mut input, &model, Action::Folders);
        click(&mut input, &model, Action::NewFolder);
        *input.market.as_mut().unwrap().edit_name().unwrap() = "Upgrades".into();
        click(&mut input, &model, Action::SaveFolder);
        click(&mut input, &model, Action::Save);
        input.market = None;

        for (folder, index, action) in [
            (Folder::Named(0), 1, Action::Run(1)),
            (Folder::Unfiled, 0, Action::Run(0)),
            (Folder::Named(0), 1, Action::Live(1)),
            (Folder::Unfiled, 0, Action::Live(0)),
        ] {
            input.market = Market::open_at(&gate, path.clone()).map(Box::new);
            click(&mut input, &model, Action::Folders);
            click(&mut input, &model, Action::Choose(folder));
            let saved = click(&mut input, &model, action).unwrap();
            let id = model.begin_saved(saved, &gate).unwrap();
            input.market = None;
            let expected = if index == 1 {
                model.evaluated(id, evaluation.clone());
                &original
            } else {
                assert!(model.catalog_loaded(id, catalog.clone()));
                &priced
            };
            assert_eq!(model.apply_pending_search(), Ok(true));
            assert_eq!(&model.search().unwrap(), expected);
            model.dismiss();
        }
    }

    #[test]
    fn inspect_uses_only_the_card_and_wiki_at_both_scales() {
        let mut panel = PanelFixture::new().unwrap();
        let mut model = fixture();
        let mut item = model.item().unwrap().clone();
        item.modifiers[0].tier_info = Some(crate::data::evaluation::TierInfo {
            current: 4,
            count: Some(7),
            max: Some(2),
        });
        item.profiles.clear();
        let id = model.begin_copy(ItemAction::Inspect);
        model.copied(id, String::new());
        model.inspected(
            id,
            Inspection {
                item,
                wiki_url: String::new(),
            },
        );
        for scale in [1.0, 1.2] {
            let frame = Frame {
                size: (1920, 1080),
                scale,
                zoom: scale,
                phase: 0.,
            };
            panel
                .present(frame, &model, &Interaction::default())
                .unwrap();
            assert_eq!(panel.bounds.width, (MAIN * scale).round() as u32);
            assert!(panel.hits.iter().any(|hit| hit.target == Target::Wiki));
            assert!(panel.hits.iter().all(|hit| matches!(
                hit.target,
                Target::Wiki
                    | Target::Drag
                    | Target::Menu(Menu::Settings)
                    | Target::Close
                    | Target::ItemScroll
            )));
            assert!(
                panel
                    .rows(&model, scale)
                    .iter()
                    .flat_map(|r| &r.lines)
                    .any(|line| line.contains("Best T2"))
            );
        }
    }

    #[test]
    fn submitted_graph_owns_editor_ink_after_edit_and_drop() {
        for scale in [1.0, 1.2] {
            let size = (1920, 1080);
            let mut view = PanelFixture::new().unwrap();
            let mut oracle = PanelFixture::new().unwrap();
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
            view.present(frame(), &model, &interaction).unwrap();
            let scene = view.scene().clone();
            let mut graph = retinue_render::work::Graph::default();
            let lanes = std::num::NonZeroUsize::MIN;
            let retinue_frame::sections::Target::Pending(mut out) = scene.enqueue_surface(
                &mut graph,
                vec![0; (size.0 * size.1 * 4) as usize],
                size,
                None,
                &Default::default(),
                lanes,
            ) else {
                panic!("missing editor pixels")
            };
            view.begin_edit(Target::LevelMinimum, "999", false);
            drop(view);
            drop(scene);
            let pool = retinue_render::work::Executor::new(retinue_render::work::Limits {
                participants: lanes,
                tasks: 1,
            });
            pool.submit_frame(graph, || {}).unwrap().wait().unwrap();
            let actual = out.take().unwrap().unwrap();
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
    fn partial_hover_matches_full_paint_across_three_buffers() {
        use retinue_render::damage::{Damage, RepaintTracker};
        for (size, scale) in [
            ((1920, 1080), 1.0),
            ((2560, 1440), 1.25),
            ((2560, 1440), 2.0),
        ] {
            let mut view = PanelFixture::new().unwrap();
            let mut oracle = PanelFixture::new().unwrap();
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
            let mut view = PanelFixture::new().unwrap();
            let mut oracle = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
        let mut oracle = PanelFixture::new().unwrap();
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
        assert!(!view.advance_time(1000));
        for now in [1001, 1059, 1060] {
            assert!(view.advance_time(now));
            let repair = view
                .target_damage(Some(Target::Results))
                .bounds(size)
                .unwrap();
            view.paint_region(&mut partial, frame(), &model, &interaction, repair)
                .unwrap();
            oracle.time = now;
            oracle
                .paint(&mut full, frame(), &model, &interaction)
                .unwrap();
            assert_same_pixels(&partial, &full, size.0, "listing age");
        }
        assert_eq!(view.age_deadline, Some(1120));
        assert!(!view.advance_time(1061));
        assert!(view.advance_time(1000));
        view.preview_time = Some(1000);
        assert!(!view.advance_time(1200));
    }

    #[test]
    fn item_border_is_continuous_and_value_and_error_plaques_coexist() {
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        model.estimate = Some(crate::data::evaluation::Estimate {
            amount: 40.0,
            currency: "exalted".into(),
            ..Default::default()
        });
        model.error = Some("Trade service unavailable".into());
        for scale in [1.0, 1.25, 2.0] {
            let size = (2560, 1440);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            let rows = view.rows(&model, scale);
            let layout = view.layout(size, (0, 0), scale, &rows, 0, true, &model);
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
        let mut view = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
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

        let mut view = PanelFixture::new().unwrap();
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
    fn visit_pages_have_bounded_targets_without_clicks_on_history_rows() {
        let mut panel = PanelFixture::new().unwrap();
        let mut input = Interaction::default();
        input.open_settings(&Default::default());
        input.menu = Some(Menu::Session);
        input.recap = Some(crate::presentation::progress::Recap::preview());
        for page in [None, Some(0), Some(1)] {
            input.recap_page = page.map_or(RecapPage::Summary, RecapPage::Areas);
            let frame = Frame {
                size: (720, 540),
                scale: 2.,
                zoom: 2.,
                phase: 0.,
            };
            panel
                .present(frame, &EvaluateModel::default(), &input)
                .unwrap();
            assert!(
                panel.bounds.x + panel.bounds.width <= 720
                    && panel.bounds.y + panel.bounds.height <= 540
            );
            let change = usize::from(page == Some(0));
            for target in [
                Target::ToggleMini,
                Target::CycleAfk,
                Target::ToggleAreaLog,
                Target::ResetSession,
                Target::RecapPage(RecapPage::Areas(change)),
                Target::RecapPage(RecapPage::Trades(0)),
            ] {
                let r = panel.field_rect(target).unwrap();
                assert_eq!(
                    panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                    Some(target)
                );
            }
        }
    }

    #[test]
    fn session_trades_do_not_depend_on_character_data_or_a_search() {
        let mut panel = PanelFixture::new().unwrap();
        let mut input = Interaction::default();
        input.open_settings(&Default::default());
        input.menu = Some(Menu::Session);
        input.recap_page = RecapPage::Trades(0);
        let mut model = EvaluateModel::default();
        model.offers = crate::presentation::offers::Inbox::trades_preview();
        let t = model.offers.ledger.totals;
        assert_eq!((t.count, t.valued, t.earned, t.spent), (3, 3, 8., 100.));
        let frame = Frame {
            size: (1280, 720),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        panel.present(frame, &model, &input).unwrap();
        for target in [
            Target::TradeUnit,
            Target::RecapPage(RecapPage::Summary),
            Target::RecapPage(RecapPage::Areas(0)),
        ] {
            let r = panel.field_rect(target).unwrap();
            assert_eq!(
                panel.hit((r.x + r.width / 2) as f64, (r.y + r.height / 2) as f64),
                Some(target)
            );
        }
        assert!(panel.field_rect(Target::ResetSession).is_none());
        assert!(
            panel
                .field_rect(Target::RecapPage(RecapPage::Trades(1)))
                .is_none()
        );
        model.offers.reset_session();
        assert!(model.offers.finished.is_none());
        assert_eq!(model.offers.ledger.totals.count, 0);
    }

    #[test]
    fn menus_capture_hits_and_scale_without_clipping() {
        let mut view = PanelFixture::new().unwrap();
        let model = fixture();
        for (size, scale) in [
            ((1920, 1080), 1.0),
            ((2560, 1440), 1.25),
            ((1280, 720), 1.5),
        ] {
            for menu in [
                Menu::Settings,
                Menu::Session,
                Menu::Offers,
                Menu::Waystones,
                Menu::TradeLanguage,
                Menu::League,
                Menu::Rarity,
                Menu::Status,
                Menu::Currency,
                Menu::Indexed,
            ] {
                let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
                let mut interaction = Interaction {
                    menu: Some(menu),
                    warning_settings: (menu == Menu::Waystones)
                        .then(|| Box::new(warning_settings::Editor::new(&model.waystone_warnings))),
                    recap: Some(crate::presentation::progress::Recap::preview()),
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
                if menu == Menu::Session {
                    assert!(view.hits.iter().any(|h| h.target == Target::ResetSession));
                } else if menu == Menu::Offers {
                    assert!(
                        view.hits
                            .iter()
                            .any(|h| matches!(h.target, Target::Offer(_)))
                    );
                } else if menu == Menu::Waystones {
                    assert!(view.hits.iter().any(
                        |h| h.target == Target::WarningSettings(warning_settings::Action::Save)
                    ));
                } else if menu != Menu::Settings {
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
                        Target::Option(_, _)
                            | Target::ScaleUp
                            | Target::ScaleDown
                            | Target::ToggleXp
                            | Target::ToggleCorner
                            | Target::ResetSession
                            | Target::WarningSettings(_)
                            | Target::Menu(Menu::Waystones)
                            | Target::Menu(Menu::Session)
                            | Target::Menu(Menu::Offers)
                            | Target::Offer(_)
                            | Target::Menu(Menu::TradeLanguage)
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
            let mut view = PanelFixture::new().unwrap();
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
            assert!(rect.height.abs_diff(px(3, scale)) <= 1);
            let pixel = |x| {
                let i = (((rect.y + rect.height / 2) * size.0 + x) * 4) as usize;
                &pixels[i..i + 4]
            };
            assert_eq!(pixel(rect.x + rect.width / 4), rgba(11, 11, 11, 255));
            assert_eq!(pixel(rect.x + 3 * rect.width / 4), rgba(118, 109, 78, 255));
            assert!(!view.budget_changed(view.budget_fill));
            assert!(view.budget_changed((0.4, true)));
        }
    }

    #[test]
    fn wrapped_rows_follow_item_and_effective_scale_not_filter_edits() {
        let mut panel = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        let rows = view.rows(&model, 1.0);
        let ready = view.layout((1920, 1080), (16, 32), 1.0, &rows, 0, true, &model);
        assert!(ready.find_bounds(Node::Search).is_some());
        assert!(ready.find_bounds(Node::Listings).is_none());
        model.results = Some(Default::default());
        let results = view.layout((1920, 1080), (16, 32), 1.0, &rows, 0, true, &model);
        assert!(results.find_bounds(Node::Search).is_none());
        let list = results.bounds(Node::Listings);
        assert_eq!(list.y + list.height + 12, 32 + 1080 * 95 / 100);
        let tall = view.layout((2560, 1440), (16, 32), 1.0, &rows, 0, true, &model);
        assert_eq!(
            tall.bounds(Node::Table).height + tall.bounds(Node::Listings).height,
            576
        );
        let compact = view.layout((1280, 640), (16, 0), 1.0, &rows, 0, true, &model);
        let list = compact.bounds(Node::Listings);
        assert!((32..544).contains(&list.height));
        assert!(list.y + list.height + 12 <= 640);
        assert_eq!(ready.bounds(Node::Header), results.bounds(Node::Header));
    }

    #[test]
    fn result_link_refresh_and_unresolved_rows_keep_distinct_scaled_targets() {
        for scale in [1.0, 1.25, 1.5] {
            let mut view = PanelFixture::new().unwrap();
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
        let view = PanelFixture::new().unwrap();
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
        let view = PanelFixture::new().unwrap();
        for (text, size, width) in [
            ("Gloom Finger", 19.0, 122.118),
            ("Gold Ring", 19.0, 90.037),
            ("Modifiable", ITEM_TEXT_SIZE, 72.457),
            // Fontin has a blank ffi glyph. Use the separate letter advances.
            ("Suffix", ITEM_TEXT_SIZE, ITEM_TEXT_SIZE * 5558.0 / 2048.0),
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
        let mut view = PanelFixture::new().unwrap();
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
    fn graph_lane_counts_match_at_fractional_scales() {
        for scale in [1.0, 1.2, 1.25, 1.5, 2.0] {
            let size = (1920, 1080);
            let mut reference = None;
            for threads in [1, 2, 3, 4, 6, 8] {
                let mut view =
                    PanelFixture::with_lanes(std::num::NonZeroUsize::new(threads).unwrap())
                        .unwrap();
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
        let mut view = PanelFixture::new().unwrap();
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
        view.present(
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
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        model.results = Some(Default::default());
        let render = Frame {
            size: (1920, 1080),
            scale: 1.0,
            zoom: 1.0,
            phase: 0.0,
        };
        let interaction = Interaction::default();
        view.present(render, &model, &interaction).unwrap();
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
            view.present(render, &model, &interaction).unwrap();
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
        for size in [(1920, 1080), (2560, 1440)] {
            for scale in [1.0, 1.2, 1.5] {
                for scenario in [
                    "warm-repaint",
                    "hover",
                    "hover-partial",
                    "listing-scroll",
                    "scale-change",
                ] {
                    let name = scenario;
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
                            let lanes = std::num::NonZeroUsize::new(crate::render_bench::render_threads().get() as usize).unwrap();
                            let mut view = PanelFixture::with_lanes(lanes).unwrap();
                            let input = Interaction::default();
                            let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
                            view.paint(&mut pixels, Frame { size, scale, zoom: scale, phase: 0. }, &model, &input).unwrap();
                            (view, model, input, pixels, lanes)
                        },
                        |(view, model, interaction, pixels, _), index| {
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
                            view.paint_region(pixels, frame, model, interaction, repair).unwrap();
                        },
                        |(view, _, _, pixels, lanes)| {
                            let chrome = view.artwork.cache_stats();
                            serde_json::json!({
                                "canvas_bytes": pixels.len(),
                                "final_pixels": crate::render_bench::pixel_fingerprint(pixels),
                                "repair_pixels": if scenario == "hover-partial" {
                                    view.target_damage(Some(Target::Search)).bounds(size)
                                        .map_or(0, |rect| u64::from(rect.width) * u64::from(rect.height))
                                } else {
                                    u64::from(size.0) * u64::from(size.1)
                                },
                                "render_threads": lanes.get(),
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
        crate::render_bench::report("poe2", cases);
    }

    #[test]
    fn dragging_repairs_old_and_new_content_across_buffer_ages() {
        use retinue_render::damage::RepaintTracker;

        let size = (1920, 1080);
        for scale in [1.0, 1.25, 1.5] {
            let mut view = PanelFixture::new().unwrap();
            let mut reference = PanelFixture::new().unwrap();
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
                    .present(render, &model, &interaction)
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
                view.paint_presented(&mut buffers[index], plan.repair)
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
    fn collapsed_rolls_keep_their_original_filter_index_and_reappear_when_selected() {
        let mut panel = PanelFixture::new().unwrap();
        let mut model = fixture();
        let evaluation = std::sync::Arc::make_mut(model.evaluation.as_mut().unwrap());
        evaluation.item.modifiers[0].hidden = true;
        model.filters[0].enabled = false;
        let frame = Frame {
            size: (1920, 1080),
            scale: 1.25,
            zoom: 1.25,
            phase: 0.0,
        };
        let input = Interaction::default();
        panel.present(frame, &model, &input).unwrap();
        let toggle = panel
            .hits
            .iter()
            .find(|h| h.target == Target::HiddenMods)
            .unwrap()
            .rect;
        assert_eq!(
            panel.hit((toggle.x + 4) as f64, (toggle.y + 4) as f64),
            Some(Target::HiddenMods)
        );
        let rows = panel.rows(&model, 1.25);
        assert!(!rows.iter().any(|r| r.modifier == Some(0)));
        assert!(rows.iter().any(|r| r.modifier == Some(1)));
        let query = model.restore().unwrap();
        model.show_hidden = true;
        assert!(
            panel
                .rows(&model, 1.25)
                .iter()
                .any(|r| r.modifier == Some(0))
        );
        assert_eq!(query, model.restore().unwrap());
        model.show_hidden = false;
        assert!(
            !panel
                .rows(&model, 1.25)
                .iter()
                .any(|r| r.modifier == Some(0))
        );
        model.filters[0].enabled = true;
        let selected = panel.rows(&model, 1.25);
        assert!(selected.iter().any(|r| r.modifier == Some(0)));
        assert!(!selected.iter().any(|r| r.query == Some(Target::HiddenMods)));
        model.show_hidden = true;
        model.begin_copy(ItemAction::Evaluate);
        assert!(!model.show_hidden);
    }

    #[test]
    fn title_stays_draggable_beside_the_league_link() {
        let mut view = PanelFixture::new().unwrap();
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
    fn a_replacement_row_cannot_retarget_the_displayed_copy_button() {
        let data: serde_json::Value = serde_json::from_str(include_str!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-exchange.json"
        )))
        .unwrap();
        let mut model = EvaluateModel::new("Standard".into());
        model.evaluated(
            0,
            serde_json::from_value(data["evaluation"].clone()).unwrap(),
        );
        model.results = Some(serde_json::from_value(data["results"].clone()).unwrap());
        let mut art = PanelArtwork::new().unwrap();
        let mut frames = direct::Live::default();
        let frame = Frame {
            size: (1280, 960),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        let input = Interaction::default();
        let original = model.price_note(0).unwrap();
        frames
            .prepare_scene_at(&mut art, frame, &model, &input, None)
            .unwrap();
        assert!(art.listing_action(Target::CopyPrice(0)).is_none());
        frames.presented(&mut art);
        model.results.as_mut().unwrap().listings[0].amount += 5.;
        let replacement = model.price_note(0).unwrap();
        assert_ne!(original, replacement);
        frames
            .prepare_scene_at(&mut art, frame, &model, &input, None)
            .unwrap();
        assert_eq!(
            art.listing_action(Target::CopyPrice(0)),
            Some(original.as_str())
        );
        frames.presented(&mut art);
        assert_eq!(
            art.listing_action(Target::CopyPrice(0)),
            Some(replacement.as_str())
        );
    }

    #[test]
    fn accepted_frame_publishes_scaled_input_without_a_render_buffer() {
        let mut view = PanelFixture::new().unwrap();
        let model = fixture();
        for scale in [1.0, 1.25, 2.0] {
            let render = Frame {
                size: (2560, 1600),
                scale,
                zoom: scale,
                phase: 0.0,
            };
            view.present(render, &model, &Interaction::default())
                .unwrap();
            let publications = view.input_publications;
            view.present(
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

            view.present(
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
        }
    }

    #[test]
    fn superseded_frame_never_publishes_input() {
        let mut live = direct::Live::default();
        let mut art = PanelArtwork::new().unwrap();
        let model = fixture();
        let mut input = Interaction::default();
        let mut frame = Frame {
            size: (2560, 1600),
            scale: 1.2,
            zoom: 1.,
            phase: 0.,
        };
        live.prepare_scene_at(&mut art, frame, &model, &input, None)
            .unwrap();
        live.presented(&mut art);
        let old = (art.bounds, art.pointer_regions(), art.input_publications);
        for (position, scale) in [((20, 50), 1.3), ((200, 100), 1.4)] {
            input.position = Some(position);
            frame.scale = scale;
            live.prepare_scene_at(&mut art, frame, &model, &input, None)
                .unwrap();
            assert_eq!(
                (art.bounds, art.pointer_regions(), art.input_publications),
                old
            );
        }
        let mut reference = PanelFixture::new().unwrap();
        reference.present(frame, &model, &input).unwrap();
        live.presented(&mut art);
        assert_eq!(art.input_publications, old.2 + 1);
        assert_eq!(art.bounds, reference.bounds);
        assert_eq!(art.pointer_regions(), reference.pointer_regions());
    }

    #[test]
    fn profile_controls_match_reference_padding_and_margins() {
        let mut view = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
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
        let mut view = PanelFixture::new().unwrap();
        let model = fixture();
        for scale in [1.0, 1.25] {
            let rows = view.rows(&model, scale);
            for (two_titles, height) in [(false, 34), (true, 54)] {
                let layout =
                    view.layout((1920, 1080), (16, 32), scale, &rows, 0, two_titles, &model);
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
        let mut view = PanelFixture::new().unwrap();
        let model = fixture();
        let rows = view.rows(&model, 1.0);
        let layout = |scroll| view.layout((1920, 1080), (16, 32), 1.0, &rows, scroll, true, &model);
        let first = layout(0);
        let scrolled = layout(1);
        assert!(first.find_bounds(Node::Row(0)).is_some());
        assert!(scrolled.find_bounds(Node::Row(0)).is_none());
        let survivor = Node::Row(1);
        assert!(scrolled.bounds(survivor).y < first.bounds(survivor).y);
        assert_eq!(layout(0).bounds(survivor), first.bounds(survivor));
    }

    #[test]
    fn scrolling_never_moves_search_or_changes_panel_height() {
        let mut view = PanelFixture::new().unwrap();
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
        let first = view.layout((2560, 1440), (100, 32), 1.25, &rows, 0, true, &model);
        for scroll in [1, 10, rows.len() - 1] {
            let next = view.layout((2560, 1440), (100, 32), 1.25, &rows, scroll, true, &model);
            assert_eq!(first.bounds(Node::Search), next.bounds(Node::Search));
            assert_eq!(first.bounds(Node::Root), next.bounds(Node::Root));
        }
    }
}
