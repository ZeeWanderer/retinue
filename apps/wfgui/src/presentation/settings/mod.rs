mod art;
mod content_view;
mod frame;
mod label_view;
mod row_layout;
mod row_view;
mod section_view;
mod settings_view;

use crate::{
    data::storage::Snapshot, data::storage::Usage, domain::storage::Job, domain::storage::Update,
};
use content_view::{ContentView, Item};
use label_view::LabelView;
use retinue_render::{Bounds, Color, Key as ElementKey, damage::Damage, painter::CachedFont};
use retinue_ui::{
    Rect, desktop::accesskit, desktop::accesskit::ActionRequest, desktop::accesskit::Node,
    desktop::accesskit::NodeId, desktop::accesskit::Role, desktop::accesskit::TreeInfo,
    desktop::accesskit::TreeUpdate, focus_visible::FocusVisible, scroll::Scroll,
};
use row_view::RowView;
use section_view::SectionView;
use std::{rc::Rc, time::Instant};

pub const BACKGROUND: [u8; 4] = rgb(0x181e2f);
const GROUP: [u8; 4] = rgb(0x20283e);
const TEXT: [u8; 4] = rgb(0xeff1f7);
const MUTED: [u8; 4] = rgb(0x979db0);
const RED: [u8; 4] = rgb(0xff8796);
const GREEN: [u8; 4] = rgb(0x7edb91);
const CONTENT: ElementKey = ElementKey::new("settings", u64::MAX);
const CHROME: ElementKey = ElementKey::new("settings.chrome", 1);
const VIEWPORT: ElementKey = ElementKey::new("settings.chrome", 2);

pub const fn rgb(color: u32) -> [u8; 4] {
    [color as u8, (color >> 8) as u8, (color >> 16) as u8, 255]
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Action {
    Refresh,
    ClearMemory,
    ClearRendered,
    ClearSource,
    Cancel,
    Confirm,
}

impl Action {
    pub fn id(self) -> NodeId {
        NodeId(100 + self as u64)
    }
    fn label(self) -> &'static str {
        match self {
            Self::Refresh => "Refresh",
            Self::ClearMemory => "Clear rendering memory",
            Self::ClearRendered => "Clear rendered images",
            Self::ClearSource => "Clear source assets",
            Self::Cancel => "Cancel",
            Self::Confirm => "Clear",
        }
    }
    fn destructive(self) -> bool {
        matches!(
            self,
            Self::ClearMemory | Self::ClearRendered | Self::ClearSource | Self::Confirm
        )
    }
}

enum Effect {
    None,
    Job(Job),
    ClearMemory,
}

// Activation is page policy. A host decides eligibility and delivers the
// effect; replacing the frame runtime must not implement these actions twice.
fn activation(
    action: Action,
    modal: &mut Option<Action>,
    focus: &mut Option<Action>,
    hover: &mut Option<Action>,
) -> Effect {
    match action {
        Action::Refresh => Effect::Job(Job::Refresh),
        Action::ClearMemory => Effect::ClearMemory,
        Action::ClearRendered | Action::ClearSource => {
            *modal = Some(action);
            *focus = Some(Action::Cancel);
            *hover = None;
            Effect::None
        }
        Action::Cancel => {
            *focus = modal.take();
            *hover = None;
            Effect::None
        }
        Action::Confirm => match modal.take() {
            Some(target) => {
                *focus = Some(target);
                *hover = None;
                Effect::Job(if target == Action::ClearSource {
                    Job::ClearSource
                } else {
                    Job::ClearRendered
                })
            }
            None => Effect::None,
        },
    }
}

enum Kind {
    Container,
    Group,
    Text { heading: bool },
    Button { action: Action, enabled: bool },
    Separator,
}
pub struct Settings {
    frame: frame::publication::SettingsFrame,
    host: retinue_render::RenderHost,
    pub snapshot: Snapshot,
    pub busy: bool,
    pub ready: bool,
    pub error: Option<String>,
    pub preference_error: Option<String>,
    pub ui_scale: f32,
    pub pending: Option<Job>,
    pub focus: Option<Action>,
    pub modal: Option<Action>,
    pub hover: Option<Action>,
    pub memory_generation: u64,
    pressed: Option<Action>,
    input: retinue_ui::input::Controls<Action>,
    size: (u32, u32),
    display_scale: f32,
    viewport: Rect,
    scroll: Scroll,
    offset: f32,
    dragging_scroll: Option<f64>,
    pub regular: Rc<CachedFont>,
    memory_text: String,
    image_memory: (usize, usize),
}

impl Settings {
    pub fn presentation_receipt(&self, center: Rect) -> Box<dyn FnOnce()> {
        self.frame.receipt(center, self.host.executor())
    }
    pub fn leave(&mut self) {
        self.frame.leave();
    }
    pub fn presented_center(&self) -> Option<Rect> {
        self.frame.center()
    }
    #[cfg(test)]
    pub fn set_render_host(&mut self, host: retinue_render::RenderHost) {
        self.host = host;
    }

    #[cfg(test)]
    pub fn new(snapshot: Option<Snapshot>, ui_scale: f32) -> Result<Self, String> {
        Self::with_host(
            snapshot,
            ui_scale,
            &Default::default(),
            retinue_render::RenderHost::new(retinue_render::HostPolicy::desktop()),
        )
    }
    pub(super) fn with_host(
        snapshot: Option<Snapshot>,
        ui_scale: f32,
        faces: &retinue_render::painter::FontFaces,
        host: retinue_render::RenderHost,
    ) -> Result<Self, String> {
        let regular = faces
            .load(
                include_bytes!(concat!(
                    env!("CARGO_MANIFEST_DIR"),
                    "/../../assets/fonts/roboto/Roboto-Regular.ttf"
                )),
                0,
            )
            .map_err(|e| e.to_string())?;
        let ready = snapshot.is_some();
        let snapshot = snapshot.unwrap_or_default();
        let size = (1000, 760);
        let mut view = Self {
            frame: frame::publication::SettingsFrame::new(&snapshot, !ready, size, ui_scale),
            host,
            snapshot,
            busy: !ready,
            ready,
            error: None,
            preference_error: None,
            ui_scale,
            pending: None,
            focus: None,
            modal: None,
            hover: None,
            memory_generation: 0,
            pressed: None,
            input: Default::default(),
            size,
            display_scale: 1.0,
            viewport: Rect {
                x: 0,
                y: 0,
                width: 0,
                height: 0,
            },
            scroll: Default::default(),
            offset: 0.0,
            dragging_scroll: None,
            regular: Rc::new(regular),
            memory_text: String::new(),
            image_memory: (0, 0),
        };
        view.update_memory();
        view.place_content();
        Ok(view)
    }

    fn scale(&self) -> f32 {
        self.ui_scale * self.display_scale
    }
    fn px(&self, value: f32) -> u32 {
        (value * self.scale()).round().max(1.0) as u32
    }

    pub fn resize(&mut self, size: (u32, u32), display_scale: f64) {
        if self.size == size && self.display_scale == display_scale as f32 {
            return;
        }
        self.size = size;
        self.display_scale = display_scale as f32;
        self.place_content();
    }

    pub fn set_scale(&mut self, scale: f32) {
        self.ui_scale = scale;
        self.relayout();
    }

    pub fn capture_bounds(&self, target: &str) -> Result<Rect, String> {
        match target {
            "window" => Ok(Rect {
                x: 0,
                y: 0,
                width: self.size.0,
                height: self.size.1,
            }),
            "settings.daemon" | "settings.storage" => self
                .frame
                .group(usize::from(target == "settings.storage"))
                .ok_or_else(|| "Capture target is not visible".into()),
            _ => Err("Unknown capture target".into()),
        }
    }

    fn relayout(&mut self) {
        self.frame.update_data(self);
        self.place_content();
    }

    pub fn update(&mut self, update: Update) {
        self.snapshot = update.snapshot;
        self.error = update.error;
        self.busy = false;
        self.ready = true;
        self.update_memory();
        self.relayout();
    }

    pub fn set_preference_error(&mut self, error: Option<String>) {
        self.preference_error = error;
        self.relayout();
    }

    fn update_memory(&mut self) {
        self.memory_text = format!(
            "{} used; {} retention budget",
            bytes(self.image_memory.0 as u64),
            bytes(self.image_memory.1 as u64)
        );
    }

    pub fn set_image_memory(&mut self, usage: (usize, usize)) {
        if self.image_memory != usage {
            self.image_memory = usage;
            let old_text = self.memory_text.clone();
            self.update_memory();
            if self.memory_text != old_text {
                self.relayout();
            }
        }
    }

    fn place_content(&mut self) {
        let header = self.px(76.0);
        self.viewport = Rect {
            x: 0,
            y: header,
            width: self.size.0,
            height: self.size.1.saturating_sub(header),
        };
        let height = self.frame.resize(self.size, self.scale());
        let now = Instant::now();
        self.scroll
            .resize(height as f32, self.viewport.height as f32, now);
        self.offset = self.scroll.offset(now).round();
        self.sync_input();
    }

    pub fn buttons(&self) -> Vec<(Action, Rect, bool)> {
        self.frame.buttons(self.modal)
    }
    fn hit(&self, position: (f64, f64)) -> Option<Action> {
        self.input
            .hit((position.0 as f32, position.1 as f32))
            .copied()
    }

    fn sync_input(&mut self) {
        let regions = self
            .buttons()
            .into_iter()
            .rev()
            .map(|(action, rect, enabled)| {
                let mut region = retinue_ui::input::ControlRegion::new(
                    action,
                    Bounds::new(
                        rect.x as f32,
                        rect.y as f32,
                        rect.width as f32,
                        rect.height as f32,
                    ),
                );
                region.enabled = enabled;
                region
            })
            .collect::<Vec<_>>();
        self.input.update(regions);
        self.pressed = self.input.captured().copied();
    }

    pub fn pointer_move(&mut self, position: (f64, f64)) -> Damage {
        self.sync_input();
        self.input.pointer(
            retinue_ui::input::PointerPhase::Move,
            (position.0 as f32, position.1 as f32),
        );
        if let Some(grab) = self.dragging_scroll {
            let thumb = self.thumb().unwrap_or(self.viewport);
            let travel = self.viewport.height.saturating_sub(thumb.height) as f64;
            if travel > 0.0 {
                self.scroll.to(
                    ((position.1 - grab - self.viewport.y as f64) / travel) as f32
                        * self.scroll.maximum(),
                    false,
                    Instant::now(),
                );
                return self.tick(Instant::now());
            }
        }
        let hover = self.hit(position);
        if hover == self.hover {
            return Damage::None;
        }
        let old = self.hover;
        self.hover = hover;
        self.buttons()
            .into_iter()
            .filter(|(a, _, _)| Some(*a) == old || Some(*a) == hover)
            .fold(Damage::None, |damage, (_, rect, _)| {
                damage.union(Damage::rect(rect.expanded(self.px(3.0))))
            })
    }

    pub fn pointer_button(&mut self, position: (f64, f64), down: bool) -> Damage {
        self.sync_input();
        let result = self
            .input
            .button(down, (position.0 as f32, position.1 as f32));
        if down && self.modal.is_none() {
            if let Some(thumb) = self.thumb() {
                if position.0 >= (self.size.0 - self.px(16.0)) as f64
                    && self.viewport.contains(position.0, position.1)
                {
                    if thumb.contains(position.0, position.1) {
                        self.dragging_scroll = Some(position.1 - thumb.y as f64);
                    } else {
                        self.wheel(
                            if position.1 < thumb.y as f64 {
                                -(self.viewport.height as f32)
                            } else {
                                self.viewport.height as f32
                            },
                            true,
                        );
                    }
                    return Damage::rect(self.viewport);
                }
            }
        }
        if down {
            self.pressed = self.input.captured().copied();
            self.focus = self.pressed;
        } else {
            self.dragging_scroll = None;
            self.pressed = None;
            if let Some(action) = result.activated {
                self.activate(action);
            }
        }
        Damage::Full
    }

    pub fn cancel_pointer(&mut self) {
        self.input.cancel();
        self.hover = None;
        self.pressed = None;
        self.dragging_scroll = None;
    }

    pub fn focus_next(&mut self, backwards: bool) {
        let order = self
            .buttons()
            .into_iter()
            .filter(|(_, _, enabled)| *enabled)
            .map(|(a, _, _)| a)
            .collect::<Vec<_>>();
        if order.is_empty() {
            return;
        }
        let current = order.iter().position(|action| Some(*action) == self.focus);
        let next = match (current, backwards) {
            (Some(index), true) => (index + order.len() - 1) % order.len(),
            (Some(index), false) => (index + 1) % order.len(),
            (None, true) => order.len() - 1,
            (None, false) => 0,
        };
        self.focus_action(order[next]);
    }

    pub fn focus_action(&mut self, action: Action) {
        self.focus = Some(action);
        if self.modal.is_none() {
            if let Some(bounds) = self.frame.control_bounds(action) {
                self.scroll.reveal(
                    bounds.y as f32 - 4.0,
                    (bounds.y + bounds.height) as f32 + 4.0,
                    self.viewport.height as f32,
                    Instant::now(),
                );
                self.offset = self.scroll.offset(Instant::now()).round();
            }
        }
    }

    pub fn activate(&mut self, action: Action) {
        if !self.frame.allows(action, self.modal) {
            return;
        }
        if !self
            .buttons()
            .iter()
            .any(|(a, _, enabled)| *a == action && *enabled)
        {
            return;
        }
        match activation(action, &mut self.modal, &mut self.focus, &mut self.hover) {
            Effect::Job(job) => {
                self.pending = Some(job);
                self.busy = true;
                self.update_memory();
                self.relayout();
            }
            Effect::ClearMemory => {
                self.memory_generation += 1;
                self.update_memory();
                self.relayout();
            }
            Effect::None => (),
        }
    }

    pub fn wheel(&mut self, delta: f32, smooth: bool) {
        if self.modal.is_none() {
            self.scroll.by(delta, smooth, Instant::now());
        }
    }

    pub fn tick(&mut self, now: Instant) -> Damage {
        let offset = self.scroll.offset(now).round();
        if self.offset == offset {
            return Damage::None;
        }
        self.offset = offset;
        self.sync_input();
        self.hover = None;
        Damage::rect(self.viewport)
    }

    pub fn deadline(&self) -> Option<Instant> {
        self.scroll.deadline(Instant::now())
    }

    fn thumb(&self) -> Option<Rect> {
        self.frame.thumb()
    }
    pub fn prepare_paint(&self, focus: FocusVisible) {
        self.frame.prepare(self, focus.shows(true, false));
    }
    pub(crate) fn program(&self) -> std::sync::Arc<retinue_frame::sections::Sections> {
        self.frame.mounted()
    }
    pub fn accessibility(&self) -> TreeUpdate {
        self.frame.accessibility()
    }
    pub fn published_modal(&self) -> bool {
        self.frame.published_modal()
    }
    #[cfg(test)]
    fn present(&self) {
        self.prepare_paint(FocusVisible::default());
        self.presentation_receipt(Rect {
            width: self.size.0,
            height: self.size.1,
            ..Default::default()
        })();
    }
    pub fn access(&mut self, request: ActionRequest) {
        if let Some((action, _, _)) = self
            .buttons()
            .into_iter()
            .find(|(a, _, enabled)| a.id() == request.target_node && *enabled)
        {
            match request.action {
                accesskit::Action::Click => self.activate(action),
                accesskit::Action::Focus => {
                    self.focus_action(action);
                }
                _ => (),
            }
        }
    }
}

fn accessibility_tree<'a>(
    modal: Option<Action>,
    focus: Option<Action>,
    buttons: impl IntoIterator<Item = (Action, Rect, bool)>,
    labels: impl IntoIterator<Item = (u64, &'a str, bool, Rect)>,
) -> TreeUpdate {
    let mut nodes = Vec::new();
    let mut children = Vec::new();
    for (action, rect, enabled) in buttons {
        let mut node = Node::new(Role::Button);
        node.set_label(action.label());
        node.set_bounds(access_rect(rect));
        if enabled {
            node.add_action(accesskit::Action::Click);
            node.add_action(accesskit::Action::Focus);
        } else {
            node.set_disabled();
        }
        children.push(action.id());
        nodes.push((action.id(), node));
    }
    if modal.is_none() {
        for (index, value, heading, rect) in labels {
            let id = NodeId(1000 + index);
            let mut node = Node::new(if heading { Role::Heading } else { Role::Label });
            node.set_label(value);
            node.set_bounds(access_rect(rect));
            children.push(id);
            nodes.push((id, node));
        }
    }
    let mut root = Node::new(if modal.is_some() {
        Role::Dialog
    } else {
        Role::GenericContainer
    });
    root.set_label(modal.map_or("Warframe settings", Action::label));
    if modal.is_some() {
        root.set_modal();
    }
    root.set_children(children);
    nodes.push((NodeId(2), root));
    TreeUpdate {
        nodes,
        tree: Some(TreeInfo::new(NodeId(2))),
        tree_id: accesskit::TreeId::ROOT,
        focus: focus.map_or(NodeId(2), Action::id),
    }
}

struct Builder<'a> {
    kinds: Vec<Kind>,
    scale: f32,
    regular: &'a Rc<CachedFont>,
    medium: &'a Rc<CachedFont>,
}

impl Builder<'_> {
    fn content(
        &mut self,
        snapshot: &Snapshot,
        busy: bool,
        memory_text: &str,
        preference_error: Option<&str>,
        error: Option<&str>,
    ) -> ContentView {
        let mut rows = Vec::new();
        if let Some(error) = preference_error {
            rows.push(self.text(error, 14.0, RED, false));
        }
        rows.push(self.text("Daemon", 13.0, MUTED, true));
        let daemon = if busy {
            "Checking..."
        } else if snapshot.source.is_ok() {
            "Available"
        } else {
            "Unavailable"
        };
        let description = snapshot
            .source
            .as_ref()
            .err()
            .map_or("Background data service", String::as_str);
        let daemon_color = if snapshot.source.is_ok() {
            GREEN
        } else if busy {
            MUTED
        } else {
            RED
        };
        let daemon_row = self.row(
            "Retinue daemon",
            description,
            daemon,
            None,
            Some((Action::Refresh, !busy)),
            daemon_color,
        );
        rows.push(self.group(vec![daemon_row]));
        rows.push(self.text("Storage", 13.0, MUTED, true));
        let memory_row = self.row(
            "Rendering memory",
            "Glyphs and prepared images kept for this window.",
            memory_text,
            None,
            Some((Action::ClearMemory, true)),
            TEXT,
        );
        let (usage_text, path, color) = usage(&snapshot.rendered);
        let rendered_row = self.row(
            "Rendered images",
            "Resolution-specific images generated from source assets.",
            &usage_text,
            path.as_deref(),
            Some((Action::ClearRendered, !busy && snapshot.rendered.is_ok())),
            color,
        );
        let (usage_text, path, color) = usage(&snapshot.source);
        let source_row = self.row(
            "Source assets",
            "Original images managed by Retinue daemon.",
            &usage_text,
            path.as_deref(),
            Some((Action::ClearSource, !busy && snapshot.source.is_ok())),
            color,
        );
        rows.push(self.group(vec![memory_row, rendered_row, source_row]));
        if let Some(error) = error {
            rows.push(self.text(error, 14.0, RED, false));
        }
        ContentView {
            items: rows,
            scale: self.scale,
        }
    }

    fn group(&mut self, rows: Vec<RowView>) -> Item {
        let mut children = Vec::new();
        for (index, row) in rows.into_iter().enumerate() {
            let separator = if index != 0 {
                let id = self.kinds.len();
                self.kinds.push(Kind::Separator);
                Some(ElementKey::new("settings", id as u64))
            } else {
                None
            };
            children.push((separator, row));
        }
        let id = self.kinds.len();
        self.kinds.push(Kind::Group);
        Item::Section(SectionView {
            id: ElementKey::new("settings", id as u64),
            rows: children,
            scale: self.scale,
        })
    }
    fn text(&mut self, value: &str, size: f32, color: [u8; 4], heading: bool) -> Item {
        Item::Label(self.label(value, size, color, heading))
    }

    fn label(&mut self, value: &str, size: f32, color: [u8; 4], heading: bool) -> LabelView {
        let size = size * self.scale;
        let id = self.kinds.len();
        self.kinds.push(Kind::Text { heading });
        LabelView {
            id: ElementKey::new("settings", id as u64),
            text: value.into(),
            style: retinue_ui::drawing::TextStyle::new(
                if heading { self.medium } else { self.regular }.clone(),
                size,
                Color::from_bgra(color),
            ),
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn row(
        &mut self,
        title: &str,
        description: &str,
        value: &str,
        path: Option<&str>,
        button: Option<(Action, bool)>,
        color: [u8; 4],
    ) -> RowView {
        let mut labels = vec![
            self.label(title, 16.0, TEXT, true),
            self.label(description, 13.0, MUTED, false),
            self.label(value, 14.0, color, false),
        ];
        if let Some(path) = path {
            labels.push(self.label(path, 12.0, MUTED, false));
        }
        let button = if let Some((action, enabled)) = button {
            let id = self.kinds.len();
            self.kinds.push(Kind::Button { action, enabled });
            Some(ElementKey::new("settings", id as u64))
        } else {
            None
        };
        let id = self.kinds.len();
        self.kinds.push(Kind::Container);
        crate::presentation::settings::RowView {
            id: ElementKey::new("settings", id as u64),
            labels,
            button,
            scale: self.scale,
        }
    }
}

fn access_rect(rect: Rect) -> accesskit::Rect {
    accesskit::Rect {
        x0: rect.x as f64,
        y0: rect.y as f64,
        x1: (rect.x + rect.width) as f64,
        y1: (rect.y + rect.height) as f64,
    }
}

fn bytes(value: u64) -> String {
    if value >= 1024 * 1024 * 1024 {
        format!("{:.1} GiB", value as f64 / (1024.0 * 1024.0 * 1024.0))
    } else if value >= 1024 * 1024 {
        format!("{:.1} MiB", value as f64 / (1024.0 * 1024.0))
    } else if value >= 1024 {
        format!("{:.1} KiB", value as f64 / 1024.0)
    } else {
        format!("{value} B")
    }
}

fn usage(result: &Result<Usage, String>) -> (String, Option<String>, [u8; 4]) {
    match result {
        Ok(usage) => (
            format!("{} in {} images", bytes(usage.bytes), usage.objects),
            Some(usage.cache_root.display().to_string()),
            TEXT,
        ),
        Err(error) => (error.clone(), None, RED),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn centered_content_publishes_hits_only_after_presentation() {
        let mut view = Settings::new(Some(Snapshot::fixture()), 1.25).unwrap();
        view.resize((1600, 1400), 1.);
        view.present();
        let before = view.buttons()[0].1;
        view.resize((1700, 1350), 1.);
        assert_eq!(view.buttons()[0].1, before);
        view.present();
        let after = view.buttons()[0].1;
        assert_eq!(
            after,
            Rect {
                x: before.x + 50,
                ..before
            }
        );
        view.sync_input();
        assert_eq!(
            view.hit(((after.x + 1).into(), (after.y + 1).into())),
            Some(Action::Refresh)
        );
        let tree = view.accessibility();
        let (_, node) = tree
            .nodes
            .iter()
            .find(|(id, _)| *id == Action::Refresh.id())
            .unwrap();
        assert_eq!(node.bounds(), Some(access_rect(after)));
    }

    #[test]
    fn destructive_actions_require_confirmation_and_modal_traps_focus() {
        let mut view = Settings::new(Some(Snapshot::fixture()), 1.0).unwrap();
        view.present();
        view.activate(Action::ClearSource);
        assert_eq!(view.modal, Some(Action::ClearSource));
        assert!(view.pending.is_none());
        assert_eq!(view.focus, Some(Action::Cancel));
        view.activate(Action::Refresh);
        assert!(view.pending.is_none());
        view.present();
        view.focus_next(false);
        assert_eq!(view.focus, Some(Action::Confirm));
        view.focus_next(false);
        assert_eq!(view.focus, Some(Action::Cancel));
        view.activate(Action::Cancel);
        assert!(view.pending.is_none());
        view.present();
        view.activate(Action::ClearRendered);
        view.present();
        view.activate(Action::Confirm);
        assert!(matches!(view.pending, Some(Job::ClearRendered)));
    }

    #[test]
    fn layout_scales_wraps_and_reveals_keyboard_focus() {
        for scale in [1.0, 1.25, 1.5, 2.0] {
            let mut view = Settings::new(Some(Snapshot::fixture()), scale).unwrap();
            view.resize((900, 620), 1.0);
            view.present();
            for _ in 0..8 {
                view.focus_next(false);
                view.present();
                if view.focus == Some(Action::ClearSource) {
                    break;
                }
            }
            assert_eq!(view.focus, Some(Action::ClearSource));
            let rect = view
                .buttons()
                .into_iter()
                .find(|(action, _, _)| *action == Action::ClearSource)
                .unwrap()
                .1;
            assert_eq!(rect.height, view.px(34.0));
            assert!(rect.y >= view.viewport.y && rect.y + rect.height <= view.size.1);
            assert_eq!(view.deadline(), None);
        }
    }

    #[test]
    fn release_outside_does_not_activate() {
        let mut view = Settings::new(Some(Snapshot::fixture()), 1.0).unwrap();
        view.present();
        let rect = view.buttons()[0].1;
        view.pointer_button((rect.x as f64 + 3.0, rect.y as f64 + 3.0), true);
        view.pointer_button((0.0, 0.0), false);
        assert!(view.pending.is_none());
    }
}
