use super::evaluate::panel;
use super::evaluate::{
    evaluate_model::{self, EvaluateModel, ItemAction, Presentation},
    market::{self, Action as MarketAction, Market},
    panel::{Frame, Interaction, Menu, PanelArtwork, Target},
};
use super::progress::Receipt;
use crate::domain::{
    preferences::Preferences,
    trade::{Job, Reply, Worker},
};

use retinue_client::reload::Gate;
use retinue_ui::{
    focus::FocusDetector,
    schedule::{Deadlines, Ping, make_ping},
    surface::{Application, Input, SceneRequest},
    window_input::{Binding, ModMask, WindowInput},
};
use std::{
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};
use tokio::sync::watch;

pub struct Service {
    progress: watch::Sender<Option<Receipt>>,
    reset: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
    stop: Arc<AtomicBool>,
    wake: Ping,
    notifications: tokio::task::JoinHandle<()>,
}
impl Service {
    pub fn progress(
        &self,
        sample: &crate::Sample,
        summary: Option<retinue_protocol::poe2::SessionProgress>,
    ) {
        let next = summary.and_then(|stats| Receipt::new(sample, stats));
        if self.progress.send(next).is_ok() {
            self.wake.ping();
        }
    }

    pub fn take_reset(&self) -> bool {
        self.reset.swap(false, Ordering::AcqRel)
    }

    pub fn start(
        updates: watch::Receiver<Option<crate::Observation>>,
        stopping: Arc<AtomicBool>,
        gate: Gate,
    ) -> Result<Self, String> {
        let stop = Arc::new(AtomicBool::new(false));
        let local = stop.clone();
        let (wake, source) = make_ping().map_err(|e| e.to_string())?;
        let worker_wake = wake.clone();
        let mut notices = updates.clone();
        let (progress, receipts) = watch::channel(None);
        let reset = Arc::new(AtomicBool::new(false));
        let reset_requested = reset.clone();
        let thread = thread::Builder::new()
            .name("poe2-evaluate".into())
            .spawn(move || {
                let result = (|| {
                    let window_input = WindowInput::connect(&[
                        Binding {
                            keysym: b'e' as u32,
                            modifiers: ModMask::M1,
                        },
                        Binding {
                            keysym: 0xff1b,
                            modifiers: ModMask::default(),
                        },
                        Binding {
                            keysym: b'q' as u32,
                            modifiers: ModMask::M1,
                        },
                        Binding {
                            keysym: F9,
                            modifiers: ModMask::default(),
                        },
                        Binding {
                            keysym: b'm' as u32,
                            modifiers: ModMask::M1,
                        },
                    ])?;
                    let preferences = Preferences::load();
                    let mut model = EvaluateModel::new(preferences.league.clone());
                    model.status = preferences.status.clone();
                    model
                        .waystone_warnings
                        .clone_from(&preferences.waystone_warnings);
                    let threads = retinue_render::painter::render_thread_budget(4);
                    let app = Overlay {
                        model,
                        open_after_search: false,
                        preferences,
                        view: PanelArtwork::new()?,
                        frames: Default::default(),
                        host: retinue_render::RenderHost::new(retinue_render::HostPolicy {
                            threads: threads.get(),
                            ..retinue_render::HostPolicy::overlay()
                        }),
                        threads,
                        interaction: Interaction::default(),
                        worker: Worker::start(worker_wake)?,
                        receipts,
                        reset_requested,
                        updates,
                        focus: FocusDetector::connect("steam_app_2694490").ok(),
                        window_input,
                        game_window: None,
                        input_error: None,
                        activate_requested: None,
                        return_focus_requested: false,
                        pending_copy: None,
                        pointer_copy: None,
                        next_copy_check: Instant::now(),
                        gate,
                        stopping,
                        local: local.clone(),
                        last_animation: Instant::now(),
                        last_focus: Instant::now() - Duration::from_secs(1),
                        presentation: Presentation::default(),
                        hover_since: Instant::now(),
                        started: Instant::now(),
                        dpr: 1,
                    };
                    retinue_ui::surface::run("poe2companion", Box::new(app), local, source)
                })();
                if let Err(error) = result {
                    eprintln!("poe2companion: overlay.unavailable: {error}");
                }
            })
            .map_err(|e| e.to_string())?;
        let notice_wake = wake.clone();
        let notifications = tokio::spawn(async move {
            while notices.changed().await.is_ok() {
                notice_wake.ping();
            }
        });
        Ok(Self {
            progress,
            reset,
            thread: Some(thread),
            stop,
            wake,
            notifications,
        })
    }
}
impl Drop for Service {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        self.notifications.abort();
        self.wake.ping();
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

struct Overlay {
    model: EvaluateModel,
    open_after_search: bool,
    preferences: Preferences,
    view: PanelArtwork,
    frames: panel::direct::Live,
    host: retinue_render::RenderHost,
    threads: std::num::NonZeroU32,
    interaction: Interaction,
    worker: Worker,
    updates: watch::Receiver<Option<crate::Observation>>,
    receipts: watch::Receiver<Option<Receipt>>,
    reset_requested: Arc<AtomicBool>,
    focus: Option<FocusDetector>,
    window_input: WindowInput,
    game_window: Option<u32>,
    input_error: Option<String>,
    activate_requested: Option<ItemAction>,
    return_focus_requested: bool,
    pending_copy: Option<(u64, Option<u32>, Instant)>,
    pointer_copy: Option<String>,
    next_copy_check: Instant,
    gate: Gate,
    stopping: Arc<AtomicBool>,
    local: Arc<AtomicBool>,
    last_animation: Instant,
    last_focus: Instant,
    presentation: Presentation,
    hover_since: Instant,
    started: Instant,
    dpr: u32,
}
const F9: u32 = 0xffc6;

impl Overlay {
    fn panel_visible(&self) -> bool {
        self.presentation.visible(&self.model)
            || (self.interaction.market.is_some()
                && (self.presentation.game_active || self.presentation.keyboard))
            || (self.presentation.game_active && self.interaction.settings.is_some())
    }

    fn toggle_market(&mut self) -> bool {
        if self.model.copying {
            return false;
        }
        self.interaction.leave_panel();
        self.interaction.close_popup();
        self.interaction.drag = None;
        self.return_focus_requested = self.presentation.keyboard;
        if self.interaction.market.take().is_none() {
            self.interaction.market = Market::open(&self.gate).map(Box::new);
        }
        true
    }

    fn market_action(&mut self, action: MarketAction) {
        let Some(market) = self.interaction.market.as_mut() else {
            return;
        };
        self.interaction.focus = None;
        self.return_focus_requested = self.presentation.keyboard;
        let open = if action == MarketAction::NewSearch {
            self.model.begin_market(&self.gate).map(Some)
        } else {
            market.act(action, &self.model).and_then(|saved| {
                saved
                    .map(|s| self.model.begin_saved(s, &self.gate))
                    .transpose()
            })
        };
        match open {
            Ok(Some(id)) => {
                self.open_after_search = false;
                self.interaction = Interaction::from_settings(&self.preferences);
                self.send(if self.model.finder.is_some() {
                    Job::Catalog(id)
                } else {
                    Job::Evaluate(id, self.model.text.clone())
                });
            }
            Ok(None) => {}
            Err(error) => market.error = Some(error),
        }
    }

    fn toggle_settings(&mut self) -> bool {
        if self.model.copying {
            return false;
        }
        if self.interaction.market.is_some() {
            self.toggle_market();
            if self.interaction.settings.is_some() {
                return true;
            }
        }
        if self.model.visible {
            self.interaction.focus = None;
            self.interaction.selecting = false;
            self.return_focus_requested = self.presentation.keyboard;
            self.click(Target::Menu(Menu::Settings));
            return true;
        }
        if self.interaction.settings.is_some() {
            self.interaction = Interaction::default();
            return true;
        }
        self.interaction.show_xp = self.preferences.show_xp;
        self.interaction.corner_button = self.preferences.corner_button;
        self.interaction.open_settings(&self.gate)
    }

    fn predict(&mut self) {
        if let Some((id, request)) = self.model.predict() {
            if self.worker.submit(Job::Predict(id, request)).is_err() {
                self.model.predicted(id, None);
            }
        }
    }
    fn open_link(&mut self, url: String) {
        if let Some(hold) = self.gate.try_interaction() {
            match self.worker.open(url, hold) {
                Ok(()) => self.model.dismiss(),
                Err(error) => self.model.failed(self.model.generation, error),
            }
        }
    }

    fn send(&mut self, job: Job) {
        if self.worker.submit(job).is_err() {
            self.model.failed(
                self.model.generation,
                "Evaluate worker is busy; try again".into(),
            );
        }
    }
    fn search(&mut self) {
        self.search_with_refresh(true);
    }
    fn restore(&mut self, requested: bool) {
        if self.model.finder.is_some() && requested {
            self.search_with_refresh(false);
        } else if let Some(request) = self.model.restore() {
            self.send(Job::Restore(self.model.generation, request, requested));
        }
    }
    fn search_with_refresh(&mut self, refresh: bool) {
        if self.model.action != ItemAction::Evaluate
            || self.model.loading
            || self.model.retry_after() > 0
        {
            return;
        }
        if self.model.finder.is_some() && self.model.catalog().is_none() {
            self.model.loading = true;
            self.model.error = None;
            self.send(Job::Catalog(self.model.generation));
            return;
        }
        if self.model.evaluation.is_none() && !self.model.text.is_empty() {
            self.model.loading = true;
            self.model.error = None;
            self.send(Job::Evaluate(
                self.model.generation,
                self.model.text.clone(),
            ));
            return;
        }
        match self.model.search() {
            Ok(mut request) => {
                request["refresh"] = serde_json::json!(refresh);
                self.send(Job::Search(self.model.generation, request));
            }
            Err(error) => self.model.error = Some(error),
        }
    }
    fn fetch(&mut self) {
        if let Some(request) = self
            .model
            .fetch(self.interaction.scroll, self.view.visible_listings)
        {
            self.send(Job::Fetch(self.model.generation, request));
        }
    }
    fn field(&mut self) -> Option<&mut String> {
        match self.interaction.focus? {
            Target::MarketName => self.interaction.market.as_mut()?.edit_name(),
            Target::ItemName => Some(&mut self.model.finder.as_mut()?.text),
            Target::MaxPrice => Some(&mut self.model.finder.as_mut()?.max_price),
            Target::LevelMinimum => Some(&mut self.model.level.min),
            Target::LevelMaximum => Some(&mut self.model.level.max),
            Target::Minimum(i) => self.model.filters.get_mut(i).map(|f| &mut f.min),
            Target::Maximum(i) => self.model.filters.get_mut(i).map(|f| &mut f.max),
            _ => None,
        }
    }
    fn begin_edit(&mut self, target: Target, select: bool) -> bool {
        if !self.interaction.focus_field(target, &self.model) {
            return false;
        }
        if let Some(value) = self.field().cloned() {
            self.view.begin_edit(target, &value, select);
        }
        true
    }
    fn sync_editor(&mut self) {
        let value = self.view.editor.text();
        if let Some(field) = self.field()
            && *field != value
        {
            *field = value;
            if self.interaction.focus == Some(Target::MarketName) {
                if let Some(market) = self.interaction.market.as_mut() {
                    market.confirm = None;
                    market.error = None;
                }
            } else {
                if self.interaction.focus == Some(Target::ItemName)
                    && let Some(finder) = &mut self.model.finder
                {
                    finder.edited();
                }
                self.change();
            }
        }
    }
    fn insert_text(&mut self, text: &str) {
        let accept: fn(&str) -> bool = match self.interaction.focus {
            Some(Target::MarketName) => market::valid_text,
            Some(Target::ItemName) => |s| s.len() <= 256 && !s.chars().any(char::is_control),
            Some(Target::MaxPrice) => {
                |s| !s.starts_with(['-', '+']) && evaluate_model::numeric_edit(s)
            }
            _ => evaluate_model::numeric_edit,
        };
        if self.interaction.focus.is_some() && self.view.editor.insert(text, accept) {
            self.sync_editor();
        }
    }
    fn change(&mut self) {
        self.open_after_search = false;
        self.model.invalidate();
        self.interaction.scroll = 0;
        self.restore(false);
    }
    fn escape(&mut self) {
        if let Some(market) = self.interaction.market.as_mut() {
            self.return_focus_requested = self.presentation.keyboard;
            self.interaction.focus = None;
            if !market.back() {
                self.toggle_market();
            }
            return;
        }
        if !self.interaction.close_popup() {
            if self.interaction.settings.is_some() {
                self.interaction = Interaction::default();
                return;
            }
            self.open_after_search = false;
            self.model.dismiss();
        }
    }
    fn save_preferences(&mut self) {
        self.preferences.league = self.model.league.clone();
        self.preferences.status = self.model.status.clone();
        if let Err(e) = self.preferences.save() {
            eprintln!("poe2companion: evaluate.preferences: {e}");
        }
    }
    fn click(&mut self, target: Target) {
        match target {
            Target::Close if self.interaction.market.is_some() => {
                self.toggle_market();
                return;
            }
            Target::Market(action) => return self.market_action(action),
            _ if self.interaction.market.is_some() => return,
            _ => {}
        }
        if self.model.evaluation.is_none()
            && self.model.catalog().is_none()
            && !matches!(
                target,
                Target::Close
                    | Target::OpenSettings
                    | Target::OpenMarket
                    | Target::ToggleCorner
                    | Target::ToggleXp
                    | Target::ResetSession
                    | Target::ScaleUp
                    | Target::ScaleDown
                    | Target::Search
                    | Target::Wiki
                    | Target::Menu(Menu::Settings | Menu::Session | Menu::Warning(_))
                    | Target::Warning(_)
                    | Target::DismissMenu
            )
        {
            return;
        }
        match target {
            Target::OpenMarket => {
                self.toggle_market();
            }
            Target::OpenSettings => {
                self.toggle_settings();
            }
            Target::Close if self.interaction.settings.is_some() => {
                self.interaction = Interaction::default();
            }
            Target::Close => self.model.dismiss(),
            Target::Warning(action) => {
                if self.interaction.change_warning(&mut self.model, action) {
                    self.preferences
                        .waystone_warnings
                        .clone_from(&self.model.waystone_warnings);
                    self.save_preferences();
                }
            }
            Target::Wiki => {
                if let Some(inspection) = &self.model.inspection {
                    self.open_link(inspection.wiki_url.clone());
                }
            }
            Target::Menu(menu) => {
                let was_open = self.interaction.menu == Some(menu);
                self.interaction.close_popup();
                if !was_open && !(self.interaction.settings.is_some() && menu == Menu::Settings) {
                    self.interaction.menu = Some(menu);
                    self.interaction.menu_anchor = self.view.field_rect(target);
                }
            }
            Target::DismissMenu => {
                self.interaction.close_popup();
            }
            Target::Option(menu, index) => {
                let choice = menu
                    .choices(&self.model)
                    .nth(index)
                    .map(|(id, _)| id.map(str::to_owned));
                if let Some(choice) = choice {
                    let refresh = self.model.results.is_some();
                    match menu {
                        Menu::Currency if self.model.exchange_id().is_some() => {
                            self.model.quote = choice
                        }
                        Menu::Status if self.model.exchange_id().is_some() => {
                            self.model.exchange_status = choice
                        }
                        Menu::Status => self.model.status = choice.unwrap_or_else(|| "any".into()),
                        Menu::League => self.model.league = choice.unwrap_or_default(),
                        Menu::Rarity => self.model.rarity = choice,
                        Menu::Currency => self.model.currency = choice,
                        Menu::Indexed => self.model.indexed = choice,
                        Menu::Settings | Menu::Session | Menu::Warning(_) => {}
                    }
                    if refresh && !matches!(menu, Menu::Rarity | Menu::League) {
                        self.open_after_search = false;
                        self.model.refresh_results();
                        self.restore(true);
                    } else {
                        self.change();
                    }
                    self.save_preferences();
                    if menu == Menu::League
                        || (menu == Menu::Currency && self.model.exchange_id().is_some())
                    {
                        self.predict();
                    }
                }
                self.interaction.menu = None;
            }
            Target::Suggestion(index) => {
                if self.model.finder.as_mut().is_some_and(|f| f.select(index)) {
                    self.change();
                    self.begin_edit(Target::MaxPrice, true);
                }
            }
            Target::Variant(index) => {
                if self.model.choose_variant(index) {
                    self.interaction.item_scroll = 0;
                    self.change();
                }
            }
            Target::EstimateInfo => {
                if let Some((id, request)) = self.model.toggle_estimate()
                    && self.worker.submit(Job::Predict(id, request)).is_err()
                {
                    self.model.predicted(id, None);
                }
            }
            Target::ApplySuggestions => {
                if self.model.apply_suggestions() {
                    self.change();
                }
            }
            Target::Sort(column) => {
                self.model.sort_by(column);
                self.open_after_search = false;
                self.restore(true);
            }
            Target::Level => {
                self.model.level.enabled = !self.model.level.enabled;
                self.change();
            }
            Target::Condition(index) => {
                if let Some(enabled) = self.model.conditions.get_mut(index) {
                    *enabled = !*enabled;
                    self.change();
                }
            }
            Target::Base => {
                self.model.base = !self.model.base;
                self.change();
            }
            Target::Modifier(i) => {
                if let Some(f) = self.model.filters.get_mut(i) {
                    f.enabled = !f.enabled;
                    self.change();
                }
            }
            Target::Include(i) => {
                if let Some(filter) = self.model.filters.get_mut(i)
                    && !filter.enabled
                {
                    filter.enabled = true;
                    self.change();
                }
            }
            Target::Clear => {
                for f in &mut self.model.filters {
                    f.enabled = false;
                }
                self.change();
            }
            Target::Profile(profile) => {
                self.model.apply_profile(profile);
                self.change();
            }
            Target::Search => self.search(),
            Target::CopyPrice(index) => self.pointer_copy = self.model.price_note(index),
            Target::Trade | Target::TradeLink => {
                if let Some(url) = self.model.trade_url() {
                    self.open_link(url.to_owned());
                } else {
                    self.search();
                    self.open_after_search = self.model.loading;
                }
            }
            Target::ToggleCorner => {
                self.preferences.corner_button = !self.preferences.corner_button;
                self.interaction.corner_button = self.preferences.corner_button;
                self.save_preferences();
            }
            Target::ToggleXp => {
                self.preferences.show_xp = !self.preferences.show_xp;
                self.interaction.show_xp = self.preferences.show_xp;
                self.save_preferences();
            }
            Target::ResetSession => {
                if self.interaction.confirm_reset {
                    self.reset_requested.store(true, Ordering::Release);
                    self.interaction.close_popup();
                } else {
                    self.interaction.confirm_reset = true;
                }
            }
            Target::ScaleDown | Target::ScaleUp => {
                let delta = if target == Target::ScaleUp {
                    0.05
                } else {
                    -0.05
                };
                self.preferences.scale = ((self.preferences.scale + delta) * 20.0).round() / 20.0;
                self.preferences.scale = self.preferences.scale.clamp(0.75, 2.0);
                self.save_preferences();
            }
            _ => {}
        }
    }
}

impl Application for Overlay {
    fn visible(&self) -> bool {
        self.panel_visible() || self.interaction.hud.visible()
    }
    fn keyboard_interactive(&self) -> bool {
        (self.model.visible || self.interaction.market.is_some())
            && self.interaction.focus.is_some()
    }
    fn text_cursor(&self) -> bool {
        match self.interaction.hover {
            Some(Target::MarketName | Target::ItemName | Target::MaxPrice) => true,
            Some(Target::LevelMinimum | Target::LevelMaximum) => self.model.level.enabled,
            Some(Target::Minimum(index) | Target::Maximum(index)) => self
                .model
                .filters
                .get(index)
                .is_some_and(|filter| filter.enabled),
            _ => false,
        }
    }
    fn take_pointer_copy(&mut self) -> Option<String> {
        self.pointer_copy.take()
    }
    fn clipboard_text(&self) -> Option<String> {
        self.interaction
            .focus
            .and_then(|_| self.view.editor.selected_text())
    }
    fn pointer_regions(&self) -> Vec<retinue_ui::Rect> {
        if self.panel_visible() || self.interaction.hud.gear {
            self.frames.pointer_regions(&self.view)
        } else {
            Vec::new()
        }
    }
    fn event_fds(&self) -> std::io::Result<Vec<std::os::fd::OwnedFd>> {
        Ok(vec![self.window_input.event_fd()?])
    }
    fn deadlines(&self, now: Instant) -> Deadlines {
        let mut deadlines = Deadlines::default();
        deadlines.control(Some(self.last_focus + Duration::from_millis(100)));
        deadlines.control(
            self.pending_copy
                .map(|(_, _, started)| started + Duration::from_secs(2)),
        );
        if self.pending_copy.is_some() {
            deadlines.control(Some(self.next_copy_check));
        }
        if self.panel_visible() && self.interaction.focus.is_some() {
            deadlines.visual(Some(self.view.editor.next_blink(now)));
        }
        if self.presentation.visible(&self.model) && self.interaction.market.is_none() {
            deadlines.visual(self.frames.deadline(&self.view));
            if self.model.loading || self.model.predicting {
                deadlines.visual(Some(self.last_animation + Duration::from_millis(70)));
            }
            if self.interaction.waiting_for_hint() {
                deadlines.visual(Some(self.hover_since + Duration::from_millis(600)));
            }
            deadlines.visual(self.model.cooldown_deadline(now));
            deadlines.visual(self.model.budget.deadline(now));
            deadlines.visual(self.view.time_deadline(now));
        }
        deadlines
    }
    fn tick(&mut self, drawable: bool) -> SceneRequest {
        if self.stopping.load(Ordering::Acquire) {
            self.local.store(true, Ordering::Release);
            return SceneRequest::Idle;
        }
        let (observation_changed, observation) = {
            let current = self.updates.borrow_and_update();
            (current.has_changed(), current.clone())
        };
        let pid = observation
            .as_ref()
            .and_then(|o| o.process.as_ref())
            .map(|p| p.pid);
        let mut dirty = false;
        if observation_changed
            && let Some(snapshot) = observation.as_ref().and_then(|o| o.snapshot.as_ref())
            && self.model.observe_session(snapshot)
        {
            self.open_after_search = false;
            self.interaction.scroll = 0;
            self.save_preferences();
            if self.model.visible {
                self.predict();
                self.restore(false);
            }
            dirty = true;
        }
        if std::mem::take(&mut self.return_focus_requested) && self.presentation.keyboard {
            if let Some(focus) = &self.focus {
                match focus.request_game_focus_at_pointer(pid) {
                    Ok(requested) if cfg!(debug_assertions) => {
                        eprintln!("poe2companion: evaluate.focus_return: requested={requested}");
                    }
                    Err(error) => eprintln!("poe2companion: evaluate.focus_return: {error}"),
                    _ => {}
                }
            }
        }
        match self.window_input.poll() {
            Ok(keys) => {
                for key in keys {
                    match key {
                        0 => self.activate_requested = Some(ItemAction::Evaluate),
                        2 => self.activate_requested = Some(ItemAction::Inspect),
                        3 => dirty |= self.toggle_settings(),
                        4 => dirty |= self.toggle_market(),
                        1 if self.panel_visible() => {
                            self.escape();
                            dirty = true;
                            if cfg!(debug_assertions) {
                                eprintln!("poe2companion: evaluate.escape: game-window");
                            }
                        }
                        _ => {}
                    }
                }
            }
            Err(error) => eprintln!("poe2companion: evaluate.input: {error}"),
        }
        if self.last_focus.elapsed() >= Duration::from_millis(100) {
            self.last_focus = Instant::now();
            let window = self
                .focus
                .as_ref()
                .and_then(|focus| focus.active_game_window(pid));
            let active = window.is_some();
            self.game_window = window;
            if active != self.presentation.game_active && cfg!(debug_assertions) {
                eprintln!(
                    "poe2companion: evaluate.focus: active={active} visible={} copying={}",
                    self.model.visible, self.model.copying
                );
            }
            self.presentation.game_active = active;
        }
        if let Some(action) = self.activate_requested.take()
            && let Some(generation) = self.model.try_begin_copy(action, &self.gate)
        {
            self.open_after_search = false;
            self.presentation.blur();
            if cfg!(debug_assertions) {
                eprintln!("poe2companion: evaluate.copy: id={generation}");
            }
            self.interaction = Interaction::from_settings(&self.preferences);
            self.pending_copy = Some((generation, pid, Instant::now()));
            self.next_copy_check = Instant::now();
            dirty = true;
        }
        if let Some((generation, pid, started)) = self.pending_copy
            && (Instant::now() >= self.next_copy_check
                || started.elapsed() >= Duration::from_secs(2))
        {
            self.next_copy_check = Instant::now() + Duration::from_millis(16);
            if self
                .focus
                .as_ref()
                .is_some_and(|focus| focus.is_active(pid))
            {
                self.pending_copy = None;
                self.send(Job::Copy(generation, pid));
            } else if started.elapsed() >= Duration::from_secs(2) {
                self.pending_copy = None;
                self.model.dismiss();
                eprintln!("poe2companion: evaluate.copy: game did not regain focus");
            }
        }
        while let Ok(reply) = self.worker.receive.try_recv() {
            dirty = true;
            let showing_previous_rows = self.model.results_stale;
            match reply {
                Reply::Currencies(request, icons) => {
                    if request
                        == self
                            .model
                            .currency_request(self.preferences.scale * self.dpr as f32)
                    {
                        if self.view.currencies.len() + icons.len() > 64 {
                            self.view.currencies.clear();
                        }
                        self.view.currencies.extend(icons);
                    }
                }
                Reply::Copied(id, text) => {
                    if cfg!(debug_assertions) {
                        eprintln!(
                            "poe2companion: evaluate.copied: id={id} bytes={}",
                            text.len()
                        );
                    }
                    if id == self.model.generation
                        && !self
                            .focus
                            .as_ref()
                            .is_some_and(|focus| focus.is_active(pid))
                    {
                        self.model.dismiss();
                        continue;
                    }
                    if self.model.copied(id, text.clone()) {
                        self.send(match self.model.action {
                            ItemAction::Evaluate => Job::Evaluate(id, text),
                            ItemAction::Inspect => Job::Inspect(id, text),
                        });
                    }
                }
                Reply::Inspected(id, inspection) => self.model.inspected(id, inspection),
                Reply::Catalog(id, catalog) => {
                    let previous = self.model.league.clone();
                    if !self.model.catalog_loaded(id, catalog) {
                        continue;
                    }
                    if self.model.league != previous {
                        self.save_preferences();
                    }
                    if let Ok(true) = self.model.apply_pending_search() {
                        self.search_with_refresh(false);
                    }
                }
                Reply::Evaluated(id, e) => {
                    if cfg!(debug_assertions) {
                        eprintln!(
                            "poe2companion: evaluate.item: id={id} modifiers={}",
                            e.item.modifiers.len()
                        );
                    }
                    let current =
                        id == self.model.generation && self.model.action == ItemAction::Evaluate;
                    let previous = self.model.league.clone();
                    self.model.evaluated(id, e);
                    if !current {
                        continue;
                    }
                    let Ok(replay) = self.model.apply_pending_search() else {
                        continue;
                    };
                    if self.model.league != previous {
                        self.save_preferences();
                    }
                    if replay {
                        self.search_with_refresh(false);
                    } else {
                        self.predict();
                        self.restore(false);
                    }
                }
                Reply::Restored(id, reply, requested) => {
                    if self.model.restored(id, reply, requested) {
                        self.search_with_refresh(false);
                    }
                }
                Reply::Searched(id, r) => {
                    if cfg!(debug_assertions) {
                        eprintln!("poe2companion: evaluate.results: id={id} total={}", r.total);
                    }
                    self.model.searched(id, r);
                    if id == self.model.generation && self.open_after_search {
                        self.open_after_search = false;
                        self.click(Target::Trade);
                    }
                }
                Reply::Fetched(id, page) => self.model.fetched(id, page),
                Reply::Predicted(id, result) => {
                    if let Err(error) = &result {
                        eprintln!("poe2companion: evaluate.prediction: {error}");
                    }
                    self.model.predicted(id, result.ok().flatten());
                }
                Reply::Error(id, error, retry) => {
                    if id == self.model.generation {
                        self.open_after_search = false;
                    }
                    eprintln!("poe2companion: evaluate.error: id={id} {error}");
                    if id == self.model.generation
                        && self.model.copying
                        && !self
                            .focus
                            .as_ref()
                            .is_some_and(|focus| focus.is_active(pid))
                    {
                        self.model.dismiss();
                    } else {
                        self.model.failed(id, error);
                        if id == self.model.generation && retry > 0 {
                            self.model.retry_at =
                                Some(Instant::now() + Duration::from_secs(retry.min(86400)));
                        }
                    }
                }
            }
            if showing_previous_rows && !self.model.results_stale {
                self.interaction.scroll = 0;
            }
        }
        if self.worker.budget.has_changed().unwrap_or(false) {
            let snapshot = self.worker.budget.borrow_and_update().clone();
            if let Some(snapshot) = snapshot {
                self.model.budget.observe(snapshot, Instant::now());
                self.model.retry_at = self.model.budget.retry_at();
                dirty = true;
            }
        }
        if self.model.visible {
            let request = self
                .model
                .currency_request(self.preferences.scale * self.dpr as f32);
            self.worker.currencies.send_if_modified(|previous| {
                if *previous == request {
                    false
                } else {
                    *previous = request;
                    true
                }
            });
        }
        if observation
            .as_ref()
            .is_some_and(|o| o.status == crate::Status::Waiting)
            && (self.model.visible
                || self.interaction.settings.is_some()
                || self.interaction.market.is_some())
        {
            self.model.dismiss();
            self.interaction = Interaction::default();
            dirty = true;
        }
        if !self.model.visible && self.interaction.market.is_none() {
            self.presentation.blur();
            self.interaction.focus = None;
            self.interaction.selecting = false;
            self.interaction.listing_grab = None;
        }
        let window = if self.presentation.keyboard || self.model.copying {
            None
        } else {
            self.game_window
        };
        let idle = !self.model.visible
            && self.interaction.settings.is_none()
            && self.interaction.market.is_none();
        let show_hud = idle && self.presentation.game_active && !self.model.copying;
        let line = if show_hud
            && self.preferences.show_xp
            && !self.reset_requested.load(Ordering::Acquire)
        {
            self.receipts
                .borrow()
                .as_ref()
                .and_then(|receipt| receipt.line(observation.as_ref()?, crate::now_ms()))
        } else {
            None
        };
        let gear = show_hud
            && self.preferences.corner_button
            && observation
                .as_ref()
                .and_then(|o| o.snapshot.as_ref())
                .is_some_and(|s| {
                    s.scene == "in_game"
                        && s.player.is_some()
                        && !s.panels.values().any(|open| *open == Some(true))
                });
        dirty |= self.interaction.update_hud(line, gear);
        if idle && !self.interaction.hud.visible() {
            self.frames.clear(&mut self.view);
        }
        let bindings: &[usize] = if self.panel_visible() {
            &[0, 1, 2, 3, 4]
        } else {
            &[0, 2, 3, 4]
        };
        let error = self.window_input.bind(window, bindings).err();
        if error != self.input_error {
            if let Some(error) = &error {
                eprintln!("poe2companion: evaluate.input: {error}");
            }
            self.input_error = error;
        }
        if drawable
            && self.panel_visible()
            && self.interaction.market.is_none()
            && (self.model.loading || self.model.predicting)
            && self.last_animation.elapsed() >= Duration::from_millis(70)
        {
            self.last_animation = Instant::now();
            dirty |= self.view.has_animated_ink();
        }
        if self.panel_visible() && self.interaction.market.is_none() {
            if self.interaction.menu == Some(Menu::Session) {
                let recap = self
                    .receipts
                    .borrow()
                    .as_ref()
                    .and_then(|receipt| receipt.recap(observation.as_ref()?, crate::now_ms()));
                if self.interaction.recap != recap {
                    if recap.is_none() {
                        self.interaction.confirm_reset = false;
                    }
                    self.interaction.recap = recap;
                    dirty = true;
                }
            }
            if drawable && self.model.visible {
                dirty |= self
                    .frames
                    .deadline(&self.view)
                    .is_some_and(|at| at <= Instant::now());
                dirty |= self.view.advance_time(panel::current_time());
                dirty |= self.model.tick_cooldown();
                let now = Instant::now();
                dirty |= self.model.budget.tick(now);
                dirty |= self.view.budget_changed(self.model.budget.fill(now));
            }
            if self.model.visible {
                let was_fetching = self.model.fetching;
                self.fetch();
                dirty |= was_fetching != self.model.fetching;
            }
        }
        if drawable
            && self.panel_visible()
            && self.interaction.market.is_none()
            && self.interaction.waiting_for_hint()
            && self.hover_since.elapsed() >= Duration::from_millis(600)
        {
            self.interaction.tooltip = true;
            dirty = true;
        }
        if drawable && self.panel_visible() && self.interaction.focus.is_some() {
            dirty |= self.view.editor.tick();
        }
        SceneRequest::when(dirty)
    }
    fn input(&mut self, event: Input) -> SceneRequest {
        let physical = |x: f64, y: f64| (x * self.dpr as f64, y * self.dpr as f64);
        match event {
            Input::FocusLost => {
                self.view.cancel_pointer();
                self.return_focus_requested = false;
                if cfg!(debug_assertions) {
                    eprintln!("poe2companion: evaluate.focus_lost");
                }
                self.presentation.blur();
                self.last_focus = Instant::now() - Duration::from_secs(1);
                self.interaction.focus = None;
                self.interaction.selecting = false;
                self.interaction.drag = None;
                self.interaction.listing_grab = None;
                self.interaction.close_popup();
                self.interaction.tooltip = false;
            }
            Input::PointerLeave => {
                self.view
                    .pointer(retinue_ui::input::PointerPhase::Leave, None);
                self.return_focus_requested = self.presentation.keyboard;
                self.interaction.leave_panel();
            }
            Input::Motion(x, y) => {
                let (x, y) = physical(x, y);
                let previous = self.interaction.hover;
                self.interaction.hover = self.view.move_pointer(x, y);
                if self.interaction.listing_grab.is_some() {
                    return SceneRequest::when(self.view.scrub_listings(&mut self.interaction, y));
                }
                if previous != self.interaction.hover {
                    self.interaction.tooltip = false;
                    self.hover_since = Instant::now();
                }
                if let Some((start_x, start_y, ox, oy)) = self.interaction.drag {
                    let next = Some((
                        (ox as f64 + x - start_x).max(0.0) as u32,
                        (oy as f64 + y - start_y).max(0.0) as u32,
                    ));
                    if let Some(market) = self.interaction.market.as_mut() {
                        market.position = next;
                    } else {
                        self.interaction.position = next;
                    }
                }
                if self.interaction.selecting
                    && let Some(target) = self.interaction.focus
                {
                    self.view.edit_drag(target, x);
                }
                return SceneRequest::when(
                    self.interaction.drag.is_some()
                        || self.interaction.selecting
                        || previous != self.interaction.hover,
                );
            }
            Input::Press { x, y, shift } => {
                let (x, y) = physical(x, y);
                let hit = self.view.pointer(
                    retinue_ui::input::PointerPhase::Down(retinue_ui::input::Button::Primary),
                    Some((x, y)),
                );
                if !matches!(
                    hit,
                    Some(
                        Target::Minimum(_)
                            | Target::Maximum(_)
                            | Target::MarketName
                            | Target::ItemName
                            | Target::MaxPrice
                            | Target::LevelMinimum
                            | Target::LevelMaximum
                    )
                ) {
                    self.interaction.focus = None;
                    self.interaction.selecting = false;
                }
                if hit == Some(Target::Drag) {
                    self.interaction.drag = Some((x, y, self.view.bounds.x, self.view.bounds.y));
                } else if hit == Some(Target::ResultsScrollbar) {
                    self.view.grab_listings(&mut self.interaction, y);
                } else if let Some(
                    target @ (Target::Minimum(_)
                    | Target::Maximum(_)
                    | Target::MarketName
                    | Target::ItemName
                    | Target::MaxPrice
                    | Target::LevelMinimum
                    | Target::LevelMaximum),
                ) = hit
                {
                    if self.interaction.focus == Some(target) {
                        self.view.edit_click(target, x, shift);
                        self.interaction.selecting = true;
                    } else if self.begin_edit(target, true) {
                        self.interaction.selecting = true;
                    }
                } else if let Some(hit) = hit {
                    self.click(hit);
                }
            }
            Input::Release => {
                self.view.pointer(
                    retinue_ui::input::PointerPhase::Up(retinue_ui::input::Button::Primary),
                    None,
                );
                self.interaction.drag = None;
                self.interaction.selecting = false;
                self.interaction.listing_grab = None;
            }
            Input::Scroll {
                x,
                y,
                amount,
                shift,
                alt,
            } => {
                let (x, y) = physical(x, y);
                match self.view.hit(x, y) {
                    Some(Target::Suggestion(index)) => {
                        if let Some(finder) = &mut self.model.finder {
                            return SceneRequest::when(self.view.scroll_suggestions(
                                &mut self.interaction,
                                finder,
                                index,
                                amount,
                            ));
                        }
                    }
                    Some(
                        target @ (Target::Minimum(_)
                        | Target::Maximum(_)
                        | Target::LevelMinimum
                        | Target::LevelMaximum),
                    ) => {
                        if !self.begin_edit(target, false) {
                            return SceneRequest::Idle;
                        }
                        if let Some(field) = self.field() {
                            let value = evaluate_model::parse_number(field)
                                .ok()
                                .flatten()
                                .unwrap_or(0.0);
                            *field = evaluate_model::number(
                                value
                                    - amount
                                        * if shift {
                                            5.0
                                        } else if alt {
                                            0.1
                                        } else {
                                            1.0
                                        },
                            );
                        }
                        if let Some(value) = self.field().cloned() {
                            self.view.begin_edit(target, &value, false);
                        }
                        self.change();
                    }
                    Some(hit) => {
                        return SceneRequest::when(self.view.scroll_rows(
                            &mut self.interaction,
                            &self.model,
                            hit,
                            amount,
                        ));
                    }
                    None => return SceneRequest::Idle,
                }
            }
            Input::Paste(text) => self.insert_text(&text),
            Input::Cut => {
                if self.interaction.focus.is_some() && self.view.editor.delete_selection() {
                    self.sync_editor();
                }
            }
            Input::Key {
                symbol,
                text,
                control,
                alt,
                shift,
            } => match symbol {
                0x65 | 0x45 if alt && !control => {
                    self.activate_requested = Some(ItemAction::Evaluate)
                }
                0x71 | 0x51 if alt && !control => {
                    self.activate_requested = Some(ItemAction::Inspect)
                }
                0x6d | 0x4d if alt && !control => {
                    self.toggle_market();
                }
                F9 if !control && !alt && !shift => {
                    self.toggle_settings();
                }
                0xff1b => self.escape(),
                0xff0d | 0xff8d if self.interaction.market.is_some() => {
                    if self.interaction.focus == Some(Target::MarketName)
                        && let Some(action) = self
                            .interaction
                            .market
                            .as_ref()
                            .and_then(|m| m.name_action())
                    {
                        self.market_action(action);
                    }
                }
                0xff52 | 0xff54 if self.interaction.focus == Some(Target::ItemName) => {
                    if let Some(finder) = &mut self.model.finder {
                        finder.step(if symbol == 0xff52 { -1 } else { 1 });
                        self.interaction.hover = None;
                    }
                }
                0xff0d | 0xff8d if self.interaction.focus == Some(Target::ItemName) => {
                    if let Some(finder) = &self.model.finder {
                        if finder.selected().is_some() {
                            self.begin_edit(Target::MaxPrice, true);
                        } else {
                            self.click(Target::Suggestion(finder.cursor));
                        }
                    }
                }
                0xff0d | 0xff8d if self.interaction.focus == Some(Target::MaxPrice) => {
                    self.interaction.focus = None;
                    self.return_focus_requested = self.presentation.keyboard;
                    self.search();
                }
                0xff0d | 0xff8d => {
                    if self.interaction.focus.is_none() && self.interaction.menu.is_none() {
                        self.search();
                    }
                }
                0xff09 | 0xfe20 => {
                    if self.interaction.menu.is_some() || self.interaction.market.is_some() {
                        return SceneRequest::Idle;
                    }
                    if let Some(next) = self.view.next_field(
                        self.interaction.focus,
                        shift || symbol == 0xfe20,
                        &self.model,
                    ) {
                        self.begin_edit(next, true);
                    }
                }
                _ if self.interaction.focus.is_some() => {
                    if self.view.editor.key(symbol, control, shift) {
                        self.sync_editor();
                    } else if !control
                        && !alt
                        && let Some(text) = text
                    {
                        self.insert_text(&text);
                    }
                }
                _ => {}
            },
        }
        // Keep the panel mapped until the compositor confirms keyboard release.
        if self.interaction.focus.is_some() {
            self.presentation.keyboard = true;
        }
        SceneRequest::Resolve
    }
    fn poll_prepare(
        &mut self,
        size: (u32, u32),
        scale: u32,
    ) -> Result<std::task::Poll<()>, String> {
        self.dpr = scale;
        let phase = (self
            .last_animation
            .saturating_duration_since(self.started)
            .as_secs_f32()
            * 0.6)
            % 2.0;
        self.frames
            .prepare_scene(
                &mut self.view,
                Frame {
                    size,
                    scale: scale as f32 * self.preferences.scale,
                    zoom: self.preferences.scale,
                    phase: if phase > 1.0 { 2.0 - phase } else { phase },
                },
                &self.model,
                &self.interaction,
                Instant::now(),
            )
            .map(std::task::Poll::Ready)
    }

    fn render_host(&self) -> retinue_render::RenderHost {
        self.host.clone()
    }
    fn render_threads(&self) -> std::num::NonZeroU32 {
        self.threads
    }

    fn frame_program(&self) -> Result<std::sync::Arc<retinue_frame::sections::Sections>, String> {
        self.frames.scene()
    }

    fn presented(&mut self) {
        self.frames.presented(&mut self.view);
    }
    fn has_pending_effects(&self) -> bool {
        self.frames.has_pending_effects()
    }
}
