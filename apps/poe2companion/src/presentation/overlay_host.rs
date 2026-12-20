use super::evaluate::panel::{self, keymap, warning_settings};
use super::notes::{Action as NoteAction, Field as NoteField};
use super::offers::replies::Action as ReplyAction;
use super::presets::{Action as PresetAction, Field as PresetField};
use crate::domain::preferences::keys::{Chord, F9, Shortcut};
mod notes;
mod shortcuts;
use super::evaluate::panel::profiles::{Action as ProfileAction, Editor as ProfileEditor};
use super::evaluate::{
    evaluate_model::{self, EvaluateModel, ItemAction, Presentation},
    market::{self, Action as MarketAction, Market},
    panel::{Frame, Interaction, Menu, PanelArtwork, Target},
};
use super::live_search::Destination;
use super::progress::{MiniCycle, Receipt};
use super::tutorial::{Hint, Tutorial};
use crate::domain::preferences::tips::Tip;
use crate::domain::{
    preferences::{AfkRecap, Preferences},
    trade::{Job, Reply, Worker},
};

use retinue_client::reload::Gate;
use retinue_ui::{
    focus::GameFocus,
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
                    let preferences = Preferences::load();
                    let window_input =
                        WindowInput::connect(&shortcuts::bindings(preferences.keys))?;
                    let mut model = EvaluateModel::new(preferences.league.clone());
                    model.status = preferences.status.clone();
                    model.offers.set_options(preferences.trade_offers);
                    model.offers.replies.clone_from(&preferences.trade_replies);
                    model.live.mode = preferences.market_alerts;
                    model.log.mode = preferences.afk_recap;
                    model.log.area_log = preferences.area_log;
                    model.trade_language = preferences.trade_language;
                    model
                        .waystone_warnings
                        .clone_from(&preferences.waystone_warnings);
                    let threads = retinue_render::painter::render_thread_budget(4);
                    let app = Overlay {
                        model,
                        notebook: preferences
                            .note_wheel
                            .then(|| crate::domain::notes::Book::load().ok())
                            .flatten(),
                        open_after_search: None,
                        preferences,
                        view: PanelArtwork::new()?,
                        frames: Default::default(),
                        host: retinue_render::RenderHost::new(retinue_render::HostPolicy {
                            threads: threads.get(),
                            ..retinue_render::HostPolicy::overlay()
                        }),
                        threads,
                        interaction: Interaction::default(),
                        shortcuts: shortcuts::Shortcuts::new(worker_wake.clone()),
                        worker: Worker::start(worker_wake)?,
                        receipts,
                        mini_cycle: MiniCycle::default(),
                        tutorial: Tutorial::default(),
                        reset_requested,
                        updates,
                        focus: GameFocus::new("steam_app_2694490"),
                        window_input,
                        game_window: None,
                        input_error: None,
                        activate_requested: None,
                        return_focus_requested: false,
                        pending_copy: None,
                        pointer_copy: None,
                        link_generation: 0,
                        next_copy_check: Instant::now(),
                        gate,
                        stopping,
                        local: local.clone(),
                        last_animation: Instant::now(),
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
    notebook: Option<Arc<crate::domain::notes::Book>>,
    open_after_search: Option<(u64, Destination)>,
    preferences: Preferences,
    view: PanelArtwork,
    frames: panel::direct::Live,
    host: retinue_render::RenderHost,
    threads: std::num::NonZeroU32,
    interaction: Interaction,
    worker: Worker,
    shortcuts: shortcuts::Shortcuts,
    updates: watch::Receiver<Option<crate::Observation>>,
    receipts: watch::Receiver<Option<Receipt>>,
    mini_cycle: MiniCycle,
    tutorial: Tutorial,
    reset_requested: Arc<AtomicBool>,
    focus: GameFocus,
    window_input: WindowInput,
    game_window: Option<u32>,
    input_error: Option<String>,
    activate_requested: Option<ItemAction>,
    return_focus_requested: bool,
    pending_copy: Option<(u64, Option<u32>, Instant)>,
    pointer_copy: Option<String>,
    link_generation: u64,
    next_copy_check: Instant,
    gate: Gate,
    stopping: Arc<AtomicBool>,
    local: Arc<AtomicBool>,
    last_animation: Instant,
    presentation: Presentation,
    hover_since: Instant,
    started: Instant,
    dpr: u32,
}

impl Overlay {
    fn cancel_pointer_session(&mut self) {
        self.view.cancel_pointer();
        self.interaction.leave_panel();
        self.interaction.drag = None;
        self.interaction.offer_drag = None;
    }

    fn panel_visible(&self) -> bool {
        self.presentation.visible(&self.model)
            || ((self.interaction.has_modal() || self.interaction.settings.is_some())
                && (self.presentation.game_active || self.presentation.keyboard))
    }

    fn toggle_market(&mut self) -> bool {
        if self.model.copying
            || self.interaction.profiles.is_some()
            || self.interaction.keymap.is_some()
            || self.interaction.presets.is_some()
            || self.interaction.notes.is_some()
        {
            return false;
        }
        self.interaction.leave_panel();
        self.interaction.close_popup();
        self.interaction.drag = None;
        self.return_focus_requested = self.presentation.keyboard;
        if self.interaction.market.take().is_none() {
            self.interaction.market = Market::open(&self.gate).map(Box::new);
            if self.interaction.market.is_some() {
                self.complete_tips(&[Tip::Market]);
            }
        }
        true
    }

    fn request_link(&mut self, request: Result<serde_json::Value, String>) {
        let Some(market) = self.interaction.market.as_mut() else {
            return;
        };
        let Some(links) = &mut market.links else {
            return;
        };
        if links.pending.is_some() {
            return;
        }
        self.interaction.focus = None;
        self.return_focus_requested = self.presentation.keyboard;
        market.error = None;
        self.link_generation = self.link_generation.wrapping_add(1);
        let id = self.link_generation;
        match request.and_then(|req| {
            self.worker
                .submit(Job::Link(id, req))
                .map_err(|_| "Market is busy; try again".to_string())
        }) {
            Ok(()) => links.pending = Some(id),
            Err(reason) => market.error = Some(reason),
        }
    }

    fn market_action(&mut self, action: MarketAction) {
        let Some(market) = self.interaction.market.as_mut() else {
            return;
        };
        self.interaction.focus = None;
        self.return_focus_requested = self.presentation.keyboard;
        if action == MarketAction::Alerts {
            let old = self.preferences.market_alerts;
            self.preferences.market_alerts = old.next();
            if let Err(error) = self.preferences.save() {
                self.preferences.market_alerts = old;
                market.error = Some(error);
                return;
            }
            self.model.live.mode = self.preferences.market_alerts;
            self.model.live.sync(&self.worker.live_searches);
            return;
        }
        if action == MarketAction::Share {
            let request = market.share_request();
            if let Err(message) = market.act(action, &self.model) {
                market.error = Some(message);
                return;
            }
            return self.request_link(request);
        }
        if let Some(links) = &mut market.links {
            match action {
                MarketAction::CopyLink => {
                    market.error = None;
                    self.pointer_copy.clone_from(&links.exported);
                    links.copied = self.pointer_copy.is_some();
                    return;
                }
                MarketAction::ImportLink => {
                    let text = links.input.trim();
                    let request = if text.starts_with("exile-market:") {
                        serde_json::json!({"op":"market_share","code":text})
                    } else {
                        serde_json::json!({"op":"market_link","url":text})
                    };
                    return self.request_link(Ok(request));
                }
                MarketAction::ExportLink => return self.request_link(self.model.export_link()),
                _ => {}
            }
        }
        let open = if action == MarketAction::Exchange {
            self.model.begin_exchange(&self.gate).map(Some)
        } else if action == MarketAction::NewSearch {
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
                self.open_after_search = match action {
                    MarketAction::Live(index) => market.library.entries.get(index).map(|entry| {
                        (
                            id,
                            Destination::Live {
                                name: entry.name.clone(),
                                color: entry.color.clone(),
                            },
                        )
                    }),
                    _ => None,
                };
                self.interaction = Interaction::from_settings(&self.preferences);
                self.request_market(id);
            }
            Ok(None) => {}
            Err(error) => market.error = Some(error),
        }
    }

    fn request_market(&mut self, id: u64) {
        let job = if self.model.exchange_editor().is_some() {
            Job::ExchangeCatalog(id)
        } else if self.model.finder.is_some() {
            Job::Catalog {
                id,
                include_stats: self.model.needs_stat_catalog(),
            }
        } else {
            self.evaluate_job(id, self.model.text.clone())
        };
        self.send(job);
    }

    fn evaluate_job(&mut self, id: u64, text: String) -> Job {
        // Interpret the reply using the same rules, even if settings change in flight.
        self.model.profiles.clone_from(&self.preferences.profiles);
        Job::Evaluate(id, text, self.model.profiles.recipes())
    }

    fn toggle_settings(&mut self) -> bool {
        if self.interaction.notes.is_some()
            || self.interaction.presets.is_some()
            || self.interaction.keymap.is_some()
        {
            self.escape();
            return true;
        }
        if self.interaction.profiles.is_some() {
            self.escape();
            return true;
        }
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
        self.interaction.keys = self.preferences.keys;
        self.interaction.show_xp = self.preferences.show_xp;
        self.interaction.show_mini = self.preferences.show_mini;
        self.interaction.show_tips = self.preferences.tips.is_some();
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
    // A saved search crosses two generations: schema validation, then the query.
    fn replay(&mut self, id: u64) {
        let open = self
            .open_after_search
            .take()
            .filter(|(pending, _)| *pending == id);
        self.search_with_refresh(false);
        if self.model.loading && self.model.generation != id {
            self.open_after_search = open.map(|(_, target)| (self.model.generation, target));
        }
    }

    fn open_results(&mut self, target: Destination) {
        let language = self.model.trade_language;
        let result = self.model.trade_url().map(str::to_owned);
        let url = result.as_deref().and_then(|url| match target {
            Destination::Results => language.localize(url),
            Destination::Live { name, color } => {
                let (url, key) = language.live(url)?;
                self.model.live.register(key, name, color);
                self.model.live.sync(&self.worker.live_searches);
                Some(url)
            }
        });
        match url {
            Some(url) => self.open_link(url),
            None => self
                .model
                .failed(self.model.generation, "Invalid trade result link".into()),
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
            self.request_market(self.model.generation);
            return;
        }
        if self.model.evaluation.is_none() && !self.model.text.is_empty() {
            self.model.loading = true;
            self.model.error = None;
            let job = self.evaluate_job(self.model.generation, self.model.text.clone());
            self.send(job);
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
            Target::ReplyField => {
                Some(&mut self.interaction.replies.as_mut()?.draft.as_mut()?.text)
            }
            Target::PresetField(field) => self.interaction.presets.as_mut()?.field(field),
            Target::NoteField(field) => self.interaction.notes.as_mut()?.field(field),
            Target::ProfileName => self.interaction.profiles.as_mut()?.name(),
            Target::MarketName => self.interaction.market.as_mut()?.edit_name(),
            Target::TradeUrl => Some(&mut self.interaction.market.as_mut()?.links.as_mut()?.input),
            Target::MinPrice => Some(&mut self.model.finder.as_mut()?.min_price),
            Target::ItemName => Some(&mut self.model.finder.as_mut()?.text),
            Target::StatName => self.model.finder.as_mut()?.stat_text.as_mut(),
            Target::StockMin => Some(&mut self.model.exchange_editor_mut()?.min),
            Target::StockMax => Some(&mut self.model.exchange_editor_mut()?.max),
            Target::GroupMin => Some(&mut self.model.finder.as_mut()?.groups.current_mut().min),
            Target::GroupMax => Some(&mut self.model.finder.as_mut()?.groups.current_mut().max),
            Target::StatMin(i) => Some(
                &mut self
                    .model
                    .finder
                    .as_mut()?
                    .groups
                    .current_mut()
                    .filters
                    .get_mut(i)?
                    .min,
            ),
            Target::StatMax(i) => Some(
                &mut self
                    .model
                    .finder
                    .as_mut()?
                    .groups
                    .current_mut()
                    .filters
                    .get_mut(i)?
                    .max,
            ),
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
            if let Some(editor) = &mut self.interaction.replies {
                editor.changed();
            } else if let Some(editor) = &mut self.interaction.presets {
                editor.confirm = false;
                editor.error = None;
            } else if let Some(notes) = &mut self.interaction.notes {
                notes.error = None;
            } else if self.interaction.focus == Some(Target::ProfileName) {
                if let Some(editor) = &mut self.interaction.profiles {
                    editor.error = None;
                }
            } else if matches!(
                self.interaction.focus,
                Some(Target::MarketName | Target::TradeUrl)
            ) {
                if let Some(market) = self.interaction.market.as_mut() {
                    market.confirm = None;
                    market.error = None;
                }
            } else {
                if matches!(
                    self.interaction.focus,
                    Some(Target::ItemName | Target::StatName)
                ) && let Some(finder) = &mut self.model.finder
                {
                    finder.edited();
                    if finder.choosing() {
                        self.interaction.hover = None;
                        return;
                    }
                }
                self.change();
            }
        }
    }
    fn insert_text(&mut self, text: &str) {
        if self.interaction.focus == Some(Target::ReplyField) {
            use crate::domain::offers::replies::{LENGTH, valid_input};
            if self.view.editor.insert(text, valid_input) {
                self.sync_editor();
            } else if let Some(editor) = &mut self.interaction.replies {
                editor.error = Some(format!("Use one line of up to {LENGTH} characters"));
            }
            return;
        }
        if let Some(Target::PresetField(field)) = self.interaction.focus {
            let limit = if field == PresetField::Name { 48 } else { 256 };
            if self.view.editor.insert(text, |s| {
                s.chars().count() <= limit && !s.chars().any(char::is_control)
            }) {
                self.sync_editor();
            } else if let Some(editor) = &mut self.interaction.presets {
                editor.error = Some(format!("Use one line of up to {limit} characters"));
            }
            return;
        }
        if let Some(Target::NoteField(field)) = self.interaction.focus {
            if self.view.editor.insert(text, |value| field.valid(value)) {
                self.sync_editor();
            }
            return;
        }
        let accept: fn(&str) -> bool = match self.interaction.focus {
            Some(Target::ProfileName) => crate::domain::preferences::profiles::valid_name,
            Some(Target::MarketName) => market::valid_text,
            Some(Target::TradeUrl) => |s| s.len() <= 16384 && !s.chars().any(char::is_control),
            Some(Target::ItemName | Target::StatName) => {
                |s| s.len() <= 256 && !s.chars().any(char::is_control)
            }
            Some(Target::GroupMin | Target::GroupMax | Target::StockMin | Target::StockMax) => {
                |s| s.len() <= 10 && s.bytes().all(|c| c.is_ascii_digit())
            }
            Some(Target::MinPrice | Target::MaxPrice) => {
                |s| !s.starts_with(['-', '+']) && evaluate_model::numeric_edit(s)
            }
            _ => evaluate_model::numeric_edit,
        };
        if self.interaction.focus.is_some() && self.view.editor.insert(text, accept) {
            self.sync_editor();
        }
    }
    fn change(&mut self) {
        self.open_after_search = None;
        self.model.invalidate();
        self.interaction.scroll = 0;
        self.restore(false);
    }
    fn escape(&mut self) {
        if std::mem::take(&mut self.interaction.offer_layout) {
            return;
        }
        if self.interaction.replies.is_some() {
            self.reply_action(ReplyAction::Back);
            return;
        }
        if self.interaction.keymap.is_some() {
            self.keymap_action(keymap::Action::Cancel);
            return;
        }
        if let Some(editor) = &self.interaction.presets {
            if editor.draft.is_some() {
                self.preset_action(PresetAction::Cancel);
            } else {
                self.close_presets();
            }
            return;
        }
        if let Some(notes) = &self.interaction.notes {
            if matches!(
                notes.page,
                super::notes::Page::Preview | super::notes::Page::Edit
            ) {
                self.note_action(NoteAction::Back);
            } else {
                self.close_notes();
            }
            return;
        }
        if self.interaction.profiles.take().is_some() {
            self.interaction.leave_panel();
            self.return_focus_requested = self.presentation.keyboard;
            return;
        }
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
            if self.model.finder.as_ref().is_some_and(|f| f.choosing()) {
                self.click(Target::BackToSearch);
                return;
            }
            self.open_after_search = None;
            self.model.dismiss();
        }
    }
    fn complete_tips(&mut self, tips: &[Tip]) {
        if self.preferences.complete_tips(tips) {
            self.interaction.show_tips = self.preferences.tips.is_some();
            self.save_preferences();
        }
    }

    fn save_preferences(&mut self) {
        self.preferences.league = self.model.league.clone();
        self.preferences.status = self.model.status.clone();
        self.preferences.trade_language = self.model.trade_language;
        if let Err(e) = self.preferences.save() {
            eprintln!("poe2companion: evaluate.preferences: {e}");
        }
    }
    fn reply_action(&mut self, action: ReplyAction) {
        if self.interaction.menu != Some(Menu::Offers) {
            return;
        }
        self.interaction.leave_panel();
        self.return_focus_requested = self.presentation.keyboard;
        if action == ReplyAction::Open {
            self.interaction.replies = Some(Box::default());
            return;
        }
        let Some(editor) = &mut self.interaction.replies else {
            return;
        };
        if action == ReplyAction::Back && editor.draft.is_none() {
            self.interaction.replies = None;
            return;
        }
        let prefs = &mut self.preferences;
        let result = editor.act(action, &mut self.model.offers.replies, |book| {
            let old = std::mem::replace(&mut prefs.trade_replies, book.clone());
            if let Err(error) = prefs.save() {
                prefs.trade_replies = old;
                return Err(error);
            }
            Ok(())
        });
        if let Err(error) = result {
            editor.error = Some(error);
        } else if matches!(action, ReplyAction::Edit(_) | ReplyAction::Reset) {
            self.begin_edit(Target::ReplyField, true);
            self.return_focus_requested = false;
        }
    }

    fn change_trade_window(&mut self, change: super::offers::window::Change) {
        let old = self.preferences.trade_offers.window;
        change.apply(&mut self.preferences.trade_offers.window);
        if old == self.preferences.trade_offers.window {
            return;
        }
        if let Err(error) = self.preferences.save() {
            self.preferences.trade_offers.window = old;
            self.model.offers.error = Some(error);
            return;
        }
        self.model.offers.options.window = self.preferences.trade_offers.window;
        self.model.offers.error = None;
    }

    fn profile_action(&mut self, action: ProfileAction) {
        self.return_focus_requested = self.presentation.keyboard;
        self.interaction.leave_panel();
        self.interaction.close_popup();
        if action == ProfileAction::Open {
            self.interaction.profiles = Some(Box::new(ProfileEditor::new(
                self.preferences.profiles.clone(),
            )));
            return;
        }
        let Some(editor) = &mut self.interaction.profiles else {
            return;
        };
        if action == ProfileAction::Save {
            if let Err(message) = editor.draft.validate() {
                editor.error = Some(message.to_owned());
                return;
            }
            let old = std::mem::replace(&mut self.preferences.profiles, editor.draft.clone());
            if let Err(message) = self.preferences.save() {
                self.preferences.profiles = old;
                editor.error = Some(message);
                return;
            }
            self.model.show_hidden = self.preferences.profiles.show_hidden;
            self.interaction.profiles = None;
        } else {
            editor.act(action);
        }
    }

    fn click(&mut self, target: Target) {
        match target {
            Target::Keymap(action) => return self.keymap_action(action),
            Target::Close if self.interaction.keymap.is_some() => return self.escape(),
            _ if self.interaction.keymap.is_some() => return,
            Target::Preset(action) => return self.preset_action(action),
            Target::Close if self.interaction.presets.is_some() => return self.close_presets(),
            _ if self.interaction.presets.is_some() => return,
            Target::Note(action) => return self.note_action(action),
            Target::Close if self.interaction.notes.is_some() => return self.close_notes(),
            _ if self.interaction.notes.is_some() => return,
            Target::ProfileEditor(action) => return self.profile_action(action),
            Target::Close if self.interaction.profiles.is_some() => return self.escape(),
            _ if self.interaction.profiles.is_some() => return,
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
                    | Target::Offer(_)
                    | Target::ToggleCorner
                    | Target::ToggleTips
                    | Target::DismissTip(_)
                    | Target::ToggleXp
                    | Target::ToggleMini
                    | Target::CycleAfk
                    | Target::ToggleAreaLog
                    | Target::RecapPage(_)
                    | Target::TradeUnit
                    | Target::ResetSession
                    | Target::ScaleUp
                    | Target::ScaleDown
                    | Target::Search
                    | Target::Wiki
                    | Target::Menu(
                        Menu::Settings
                            | Menu::Session
                            | Menu::Offers
                            | Menu::Waystones
                            | Menu::TradeLanguage
                            | Menu::Warning(_)
                    )
                    | Target::Option(Menu::TradeLanguage, _)
                    | Target::Warning(_)
                    | Target::WarningSettings(_)
                    | Target::DismissMenu
            )
        {
            return;
        }
        match target {
            Target::Offer(action) => {
                use super::offers::Action;
                match action {
                    Action::Replies(action) => self.reply_action(action),
                    Action::Window(change) => self.change_trade_window(change),
                    Action::Layout => {
                        self.interaction.leave_panel();
                        self.interaction.offer_layout = !self.interaction.offer_layout;
                    }
                    Action::Manage | Action::Open(_) => {
                        if self.interaction.hud.offers && self.toggle_settings() {
                            self.interaction.menu = Some(Menu::Offers);
                            self.model.offers.act(action);
                        }
                    }
                    Action::Toggle
                    | Action::ToggleOutgoing
                    | Action::ToggleCollapse
                    | Action::TogglePartyCopy
                    | Action::RequestVolume
                    | Action::ArrivalVolume => {
                        let old = self.preferences.trade_offers;
                        let options = &mut self.preferences.trade_offers;
                        let advance = |v: u8| if v >= 100 { 0 } else { (v / 25 + 1) * 25 };
                        match action {
                            Action::RequestVolume => {
                                options.request_volume = advance(options.request_volume)
                            }
                            Action::ArrivalVolume => {
                                options.arrival_volume = advance(options.arrival_volume)
                            }
                            Action::ToggleOutgoing => options.outgoing = !options.outgoing,
                            Action::ToggleCollapse => options.collapse = !options.collapse,
                            Action::TogglePartyCopy => {
                                options.copy_party_on_done = !options.copy_party_on_done
                            }
                            _ => options.enabled = !options.enabled,
                        }
                        if let Err(error) = self.preferences.save() {
                            self.preferences.trade_offers = old;
                            self.model.offers.error = Some(error);
                            return;
                        }
                        self.model.offers.set_options(self.preferences.trade_offers);
                        self.model.log.sync(
                            self.updates.borrow().as_ref(),
                            &mut self.model.offers,
                            &self.worker.client_log,
                        );
                    }
                    _ => self.pointer_copy = self.model.offers.act(action),
                }
            }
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
            Target::WarningSettings(action) => {
                let Some(editor) = self.interaction.warning_settings.as_mut() else {
                    return;
                };
                if action != warning_settings::Action::Save {
                    editor.act(action);
                    return;
                }
                let old =
                    std::mem::replace(&mut self.preferences.waystone_warnings, editor.rules());
                if let Err(message) = self.preferences.save() {
                    self.preferences.waystone_warnings = old;
                    editor.error = Some(message);
                    return;
                }
                self.model
                    .waystone_warnings
                    .clone_from(&self.preferences.waystone_warnings);
                self.interaction.close_popup();
            }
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
                    if menu == Menu::Waystones {
                        self.interaction.warning_settings = Some(Box::new(
                            warning_settings::Editor::new(&self.model.waystone_warnings),
                        ));
                    }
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
                        Menu::TradeLanguage => {
                            if let Some(&language) =
                                crate::domain::trade_site::TradeLanguage::ALL.get(index)
                            {
                                self.model.trade_language = language;
                                self.save_preferences();
                            }
                            self.interaction.close_popup();
                            return;
                        }
                        Menu::Profiles => {
                            self.interaction.close_popup();
                            if let Some(profile) = self
                                .model
                                .item()
                                .and_then(|item| item.profiles.get(index))
                                .copied()
                            {
                                self.click(Target::Profile(profile));
                            }
                            return;
                        }
                        Menu::Currency if self.model.exchange_id().is_some() => {
                            self.model.quote = choice
                        }
                        Menu::Status
                            if self.model.exchange_id().is_some()
                                || self.model.exchange_editor().is_some() =>
                        {
                            self.model.exchange_status = choice
                        }
                        Menu::Status => self.model.status = choice.unwrap_or_else(|| "any".into()),
                        Menu::League => self.model.league = choice.unwrap_or_default(),
                        Menu::Rarity => self.model.rarity = choice,
                        Menu::GroupMode => {
                            if let Some(finder) = &mut self.model.finder
                                && let Some(mode) = evaluate_model::GroupMode::ALL
                                    .into_iter()
                                    .find(|m| Some(m.name()) == choice.as_deref())
                                && finder.groups.current_mut().set_mode(mode)
                            {
                                self.change();
                            }
                            self.interaction.close_popup();
                            return;
                        }
                        Menu::StatOption(i) => {
                            if let Some(finder) = &mut self.model.finder
                                && let Some(f) = finder.groups.current_mut().filters.get_mut(i)
                                && let Some(option) = f.stat.options.get(index)
                            {
                                f.option = Some(option.clone());
                                self.change();
                            }
                            self.interaction.close_popup();
                            return;
                        }
                        Menu::Currency => self.model.currency = choice,
                        Menu::Indexed => self.model.indexed = choice,
                        Menu::Settings
                        | Menu::Session
                        | Menu::Offers
                        | Menu::Waystones
                        | Menu::Warning(_) => {}
                    }
                    if refresh && !matches!(menu, Menu::Rarity | Menu::League) {
                        self.open_after_search = None;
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
            Target::AddStat if self.model.can_add_stat() => {
                self.change();
                if self.model.finder.as_mut().is_some_and(|f| f.open_stats()) {
                    self.begin_edit(Target::StatName, true);
                } else {
                    self.model.loading = true;
                    self.send(Job::Catalog {
                        id: self.model.generation,
                        include_stats: true,
                    });
                }
            }
            Target::ExchangeSide(side) => {
                self.open_after_search = None;
                if let Some(finder) = &mut self.model.finder {
                    finder.pick_side(Some(side));
                    self.begin_edit(Target::ItemName, true);
                }
            }
            Target::ExchangeClear => {
                if let Some(exchange) = self.model.exchange_editor_mut() {
                    exchange.clear();
                    self.change();
                    self.begin_edit(Target::ItemName, true);
                }
            }
            Target::ExchangeSwap | Target::GroupBySeller => {
                if let Some(exchange) = self.model.exchange_editor_mut() {
                    if target == Target::ExchangeSwap {
                        exchange.swap();
                    } else {
                        exchange.collapse = !exchange.collapse;
                    }
                    self.change();
                } else if target == Target::GroupBySeller
                    && let Some(finder) = &mut self.model.finder
                {
                    finder.ungrouped = !finder.ungrouped;
                    self.change();
                }
            }
            Target::BackToSearch => {
                if let Some(finder) = &mut self.model.finder {
                    if finder.exchange.is_some() {
                        finder.pick_side(None);
                        self.model.error = None;
                    } else {
                        finder.close_stats();
                    }
                }
                self.interaction.focus = None;
                self.return_focus_requested = self.presentation.keyboard;
            }
            Target::StatGroup(index) => {
                if let Some(finder) = &mut self.model.finder {
                    finder.groups.select(index);
                }
            }
            Target::AddGroup => {
                if let Some(finder) = &mut self.model.finder {
                    finder.groups.add();
                }
            }
            Target::RemoveGroup => {
                if let Some(finder) = &mut self.model.finder {
                    finder.groups.remove();
                    self.change();
                }
            }
            Target::ToggleStat(i) => {
                if let Some(finder) = &mut self.model.finder
                    && let Some(f) = finder.groups.current_mut().filters.get_mut(i)
                {
                    f.disabled = !f.disabled;
                    self.change();
                }
            }
            Target::StatPage(page) => {
                if let Some(finder) = &mut self.model.finder
                    && page
                        < finder
                            .groups
                            .current()
                            .filters
                            .len()
                            .div_ceil(evaluate_model::Finder::PAGE)
                {
                    finder.groups.page = page;
                }
            }
            Target::RemoveStat(i) => {
                if self.model.finder.as_mut().is_some_and(|f| f.remove_stat(i)) {
                    self.change();
                }
            }
            Target::Suggestion(index) if self.model.exchange_editor().is_some() => {
                self.model.toggle_exchange_choice(index);
                self.interaction.scroll = 0;
                self.begin_edit(Target::ItemName, true);
            }
            Target::Suggestion(index) => {
                let Some(finder) = &mut self.model.finder else {
                    return;
                };
                let adding_stat = finder.stat_text.is_some();
                if !finder.select(index) {
                    return;
                }
                let field = if adding_stat {
                    finder.groups.current().filters.last().and_then(|f| {
                        f.stat
                            .numeric
                            .then(|| Target::StatMin(finder.groups.current().filters.len() - 1))
                    })
                } else {
                    if finder.selected().is_some_and(|item| item.name.is_some()) {
                        self.model.rarity = None;
                    }
                    Some(Target::MaxPrice)
                };
                self.change();
                self.interaction.focus = None;
                if let Some(field) = field {
                    self.begin_edit(field, true);
                } else {
                    self.return_focus_requested = self.presentation.keyboard;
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
                self.open_after_search = None;
                if self.model.exchange_editor().is_some() {
                    self.interaction.scroll = 0;
                } else {
                    self.restore(true);
                }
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
            Target::HiddenMods => {
                self.model.show_hidden = !self.model.show_hidden;
                self.interaction.item_scroll = 0;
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
            Target::ListingStats(index) => {
                let Some(id) = self.view.listing_action(Target::ListingStats(index)) else {
                    return;
                };
                if self
                    .model
                    .results
                    .as_ref()
                    .and_then(|r| r.listings.get(index))
                    .is_none_or(|row| row.id != id)
                {
                    return;
                }
                if let Some(id) = self.model.add_listing_stats(index) {
                    self.send(Job::Catalog {
                        id,
                        include_stats: true,
                    });
                } else if self.model.results.is_none() {
                    self.interaction.scroll = 0;
                }
            }
            Target::CopyPrice(index) => {
                self.pointer_copy = self
                    .view
                    .listing_action(Target::CopyPrice(index))
                    .map(str::to_owned);
            }
            Target::Trade | Target::TradeLink => {
                if self.model.trade_url().is_some() {
                    self.open_results(Destination::Results);
                } else {
                    self.search();
                    self.open_after_search = self
                        .model
                        .loading
                        .then_some((self.model.generation, Destination::Results));
                }
            }
            Target::DismissTip(tip) => {
                if self.interaction.hud.tip.is_some_and(|h| h.kind == tip) {
                    self.complete_tips(&[tip]);
                    self.interaction.hud.tip = None;
                }
            }
            Target::ToggleTips => {
                self.tutorial = Tutorial::default();
                self.preferences.tips = self.preferences.tips.is_none().then(Default::default);
                self.interaction.show_tips = self.preferences.tips.is_some();
                self.save_preferences();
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
            Target::ToggleAreaLog | Target::CycleAfk => {
                if target == Target::ToggleAreaLog {
                    self.preferences.area_log = !self.preferences.area_log;
                    self.model.log.area_log = self.preferences.area_log;
                } else {
                    self.preferences.afk_recap = self.preferences.afk_recap.next();
                    self.model.log.mode = self.preferences.afk_recap;
                }
                self.model.log.sync(
                    self.updates.borrow().as_ref(),
                    &mut self.model.offers,
                    &self.worker.client_log,
                );
                self.save_preferences();
            }
            Target::ToggleMini => {
                self.preferences.show_mini = !self.preferences.show_mini;
                self.interaction.show_mini = self.preferences.show_mini;
                self.save_preferences();
            }
            Target::RecapPage(page) => {
                self.interaction.recap_page = page;
                self.interaction.confirm_reset = false;
            }
            Target::TradeUnit => {
                self.model.offers.ledger.cycle();
                self.interaction.confirm_reset = false;
            }
            Target::ResetSession => {
                if self.interaction.confirm_reset {
                    self.model.offers.reset_session();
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
        self.panel_visible() || self.interaction.hud_visible() || self.interaction.notice.is_some()
    }
    fn keyboard_interactive(&self) -> bool {
        self.capture_shortcut()
            || ((self.model.visible
                || self.interaction.has_modal()
                || self.interaction.settings.is_some())
                && self.interaction.focus.is_some())
    }
    fn capture_shortcut(&self) -> bool {
        self.interaction
            .keymap
            .as_ref()
            .is_some_and(|editor| editor.listening.is_some())
    }
    fn text_cursor(&self) -> bool {
        self.interaction
            .hover
            .is_some_and(|target| self.interaction.can_focus(target, &self.model))
    }
    fn take_pointer_copy(&mut self) -> Option<String> {
        self.pointer_copy.take()
    }
    fn paste_limit(&self) -> usize {
        if matches!(
            self.interaction.focus,
            Some(Target::NoteField(NoteField::Line(_)))
        ) {
            return crate::domain::notes::MAX_TEXT_BYTES;
        }
        if self.interaction.focus == Some(Target::TradeUrl) {
            256 * 1024
        } else {
            4096
        }
    }
    fn clipboard_text(&self) -> Option<String> {
        self.interaction
            .focus
            .and_then(|_| self.view.editor.selected_text())
    }
    fn pointer_regions(&self) -> Vec<retinue_ui::Rect> {
        if self.interaction.radial.is_some() {
            return Vec::new();
        }
        if self.panel_visible()
            || self.interaction.hud.gear
            || self.interaction.hud.offers
            || self.interaction.hud.tip.is_some()
        {
            self.frames.pointer_regions(&self.view)
        } else {
            Vec::new()
        }
    }
    fn event_fds(&self) -> std::io::Result<Vec<std::os::fd::OwnedFd>> {
        Ok(vec![self.window_input.event_fd()?])
    }
    fn game_focus(&mut self) -> Option<&mut GameFocus> {
        Some(&mut self.focus)
    }
    fn deadlines(&self, now: Instant) -> Deadlines {
        let mut deadlines = Deadlines::default();
        deadlines.visual(self.interaction.hud_deadline());
        deadlines.control(self.model.live.deadline());
        if let Some((_, until)) = &self.interaction.notice {
            deadlines.control(Some(*until));
        }
        if self.shortcuts.held.is_some() {
            deadlines.control(Some(now + Duration::from_millis(32)));
        }
        if let Some(wheel) = self.interaction.radial.as_ref() {
            deadlines.control(Some(wheel.next));
        }
        deadlines.control(Some(self.focus.deadline()));
        if self.window_input.has_pending() {
            deadlines.control(Some(now));
        }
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
        if self.presentation.visible(&self.model) && !self.interaction.has_modal() {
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
        let mut dirty = self.model.log.sync(
            observation.as_ref(),
            &mut self.model.offers,
            &self.worker.client_log,
        );
        if observation_changed
            && observation
                .as_ref()
                .is_some_and(|o| o.status == crate::Status::Waiting)
        {
            self.tutorial = Tutorial::default();
        }
        if observation_changed
            && let Some(snapshot) = observation.as_ref().and_then(|o| o.snapshot.as_ref())
            && self.model.observe_session(snapshot)
        {
            self.open_after_search = None;
            self.interaction.scroll = 0;
            self.save_preferences();
            if self.model.visible {
                self.predict();
                self.restore(false);
            }
            dirty = true;
        }
        if std::mem::take(&mut self.return_focus_requested) && self.presentation.keyboard {
            if let Some(focus) = self.focus.probe() {
                match focus.request_game_focus_at_pointer(pid) {
                    Ok(requested) if cfg!(debug_assertions) => {
                        eprintln!("poe2companion: evaluate.focus_return: requested={requested}");
                    }
                    Err(error) => eprintln!("poe2companion: evaluate.focus_return: {error}"),
                    _ => {}
                }
            }
        }
        let presses = self.window_input.presses();
        if presses.as_ref().is_ok_and(|keys| !keys.is_empty()) {
            self.focus.invalidate();
        }
        let window = self.focus.sample(pid);
        if self.game_window != window {
            self.game_window = window;
            self.presentation.game_active = window.is_some();
            if !self.presentation.game_active && !self.presentation.keyboard {
                self.cancel_pointer_session();
                self.cancel_wheel();
            }
            dirty = true;
        }
        match presses {
            Ok(keys) => {
                for press in keys {
                    if !press.belongs_to(window) || self.presentation.keyboard {
                        continue;
                    }
                    match press.binding {
                        shortcuts::NOTE.. => dirty |= self.utility_press(&press),
                        0 | 2
                            if self.interaction.notes.is_some()
                                || self.interaction.presets.is_some()
                                || self.interaction.keymap.is_some() => {}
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
        dirty |= self.update_utilities(pid);
        if let Some(action) = self.activate_requested.take()
            && let Some(generation) = self.model.try_begin_copy(action, &self.gate)
        {
            self.open_after_search = None;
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
            if self.focus.probe().is_some_and(|focus| focus.is_active(pid)) {
                self.pending_copy = None;
                self.send(Job::Copy(generation, pid));
            } else if started.elapsed() >= Duration::from_secs(2) {
                self.pending_copy = None;
                self.model.dismiss();
                eprintln!("poe2companion: evaluate.copy: game did not regain focus");
            }
        }
        while let Ok(reply) = self.worker.receive.try_recv() {
            dirty |= !matches!(&reply, Reply::ClientLog(_));
            let showing_previous_rows = self.model.results_stale;
            let listings_changed = matches!(&reply,
                Reply::Fetched(id, _) | Reply::Restored(id, _, _) | Reply::Searched(id, _)
                if *id == self.model.generation);
            match reply {
                Reply::Listings(event) => {
                    self.model
                        .live
                        .receive(event, Instant::now(), &self.worker.offer_sounds);
                }
                Reply::ClientLog(batch) => {
                    dirty |= self.model.log.receive(
                        batch,
                        &mut self.model.offers,
                        Instant::now(),
                        &self.worker.offer_sounds,
                    )
                }
                Reply::StashBases(id, bases) => self.model.offers.bases_loaded(id, bases),
                Reply::Rates(request, rates) => self.model.compared(request, rates),
                Reply::SessionRates(request, rates) => {
                    self.model
                        .offers
                        .ledger
                        .priced(request, rates, Instant::now())
                }
                Reply::Link(id, result) => {
                    let Some(market) = &mut self.interaction.market else {
                        continue;
                    };
                    let Some(links) = &mut market.links else {
                        continue;
                    };
                    if links.pending != Some(id) {
                        continue;
                    }
                    links.pending = None;
                    match result.map(|r| *r) {
                        Err(message) => market.error = Some(message),
                        Ok(crate::data::market_link::MarketLink::Library { catalog, entries }) => {
                            if let Err(message) = market.preview_import(catalog, entries) {
                                market.error = Some(message);
                            }
                        }
                        Ok(crate::data::market_link::MarketLink::Code { code }) => {
                            links.exported = Some(code);
                            links.copied = false;
                        }
                        Ok(crate::data::market_link::MarketLink::Export { url }) => {
                            links.exported = self.model.trade_language.localize(&url);
                            if links.exported.is_none() {
                                market.error = Some("Invalid trade export link".into());
                            }
                            links.copied = false;
                        }
                        Ok(link) => match self.model.import_link(link, &self.gate) {
                            Ok(()) => {
                                self.open_after_search = None;
                                self.interaction = Interaction::from_settings(&self.preferences);
                            }
                            Err(message) => market.error = Some(message),
                        },
                    }
                }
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
                Reply::ItemMiss(id, miss) => {
                    if self.model.item_missed(id) && self.presentation.game_active {
                        self.interaction.item_notice(miss);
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
                        && !self.focus.probe().is_some_and(|focus| focus.is_active(pid))
                    {
                        self.model.dismiss();
                        continue;
                    }
                    if self.model.copied(id, text.clone()) {
                        let job = match self.model.action {
                            ItemAction::Evaluate => self.evaluate_job(id, text),
                            ItemAction::Inspect => Job::Inspect(id, text),
                        };
                        self.send(job);
                    }
                }
                Reply::Inspected(id, inspection) => {
                    self.model.inspected(id, inspection);
                    if self.model.visible
                        && id == self.model.generation
                        && self.model.action == ItemAction::Inspect
                    {
                        self.complete_tips(&[Tip::Waystone, Tip::Dps]);
                    }
                }
                Reply::Catalog(id, catalog) => {
                    let previous = self.model.league.clone();
                    let adding = self.model.adding_listing();
                    if !self.model.catalog_loaded(id, catalog) {
                        continue;
                    }
                    if adding {
                        if self.model.results.is_none() {
                            self.interaction.scroll = 0;
                        }
                        continue;
                    }
                    if self
                        .model
                        .finder
                        .as_ref()
                        .is_some_and(|f| f.stat_text.is_some())
                    {
                        self.begin_edit(Target::StatName, true);
                        continue;
                    }
                    if self.model.league != previous {
                        self.save_preferences();
                    }
                    if let Ok(true) = self.model.apply_pending_search() {
                        self.replay(id);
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
                    if current
                        && self.model.visible
                        && self.model.finder.is_none()
                        && self.preferences.tips.is_some()
                    {
                        self.tutorial.evaluated(e.item.category.as_deref());
                        self.complete_tips(&[Tip::Inventory, Tip::Price]);
                    }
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
                        self.replay(id);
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
                    if id == self.model.generation && self.preferences.tips.is_some() {
                        self.tutorial.searched(Instant::now());
                    }
                    self.model.searched(id, r);
                    if id == self.model.generation
                        && let Some((_, target)) = self
                            .open_after_search
                            .take()
                            .filter(|(pending, _)| *pending == id)
                    {
                        self.open_results(target);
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
                        self.open_after_search = None;
                    }
                    eprintln!("poe2companion: evaluate.error: id={id} {error}");
                    if id == self.model.generation
                        && self.model.copying
                        && !self.focus.probe().is_some_and(|focus| focus.is_active(pid))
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
            if listings_changed && let Some(request) = self.model.comparison_request() {
                self.worker.rates.send_replace(Some(request));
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
                || self.interaction.has_modal())
        {
            self.model.dismiss();
            self.interaction = Interaction::default();
            dirty = true;
        }
        if !self.model.visible
            && !self.interaction.has_modal()
            && self.interaction.settings.is_none()
        {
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
            && !self.interaction.has_modal();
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
        let now = Instant::now();
        let away = self.model.log.display(now);
        let mut hud = panel::Hud {
            line,
            gear,
            ..Default::default()
        };
        if show_hud
            && (self.preferences.show_mini || away != AfkRecap::Off)
            && !self.reset_requested.load(Ordering::Acquire)
            && let Some(current) = observation.as_ref()
            && let Some(receipt) = self.receipts.borrow().as_ref()
        {
            let ms = crate::now_ms();
            if away == AfkRecap::Full {
                hud.afk_full = receipt.passive_recap(current, ms);
            } else {
                hud.mini = receipt.mini(current, ms).map(|totals| {
                    self.mini_cycle
                        .page(now, totals, receipt, self.model.offers.finished.as_ref())
                });
                if !self.preferences.show_mini && hud.mini.is_some() {
                    hud.closing = self.model.log.closing_seconds(now);
                }
            }
        }
        if hud.mini.is_none() {
            self.mini_cycle = MiniCycle::default();
        }
        dirty |= self.interaction.expire_notice(Instant::now(), show_hud);
        let offers = show_hud
            && observation
                .as_ref()
                .and_then(|o| o.snapshot.as_ref())
                .is_some_and(|s| self.model.offers.visible(s));
        if offers {
            dirty |= self.model.offers.tick(Instant::now());
            if let Some(id) = self.model.offers.request_bases()
                && self.worker.submit(Job::StashBases(id)).is_err()
            {
                self.model.offers.bases_loaded(id, None);
            }
        } else {
            self.interaction.offer_drag = None;
        }
        dirty |= self.model.live.expire(Instant::now());
        hud.listings = show_hud && !self.model.live.notices.is_empty();
        hud.offers = offers;
        if let Some(done) = &self.preferences.tips {
            let quiet = show_hud
                && away == AfkRecap::Off
                && !offers
                && !hud.listings
                && self.interaction.notice.is_none()
                && self.input_error.is_none();
            hud.tip = self
                .tutorial
                .update(
                    now,
                    observation.as_ref().and_then(|o| o.snapshot.as_ref()),
                    done,
                    quiet,
                )
                .map(|kind| Hint::new(kind, self.preferences.keys));
        }
        dirty |= self.interaction.update_game_hud(hud, show_hud, now);
        let error = self.bind_shortcuts(window, idle).err();
        if idle && !self.interaction.hud_visible() && self.interaction.notice.is_none() {
            self.frames.clear(&mut self.view);
        }
        dirty |= error.is_some() && self.interaction.notice.is_some();
        if error != self.input_error {
            if let Some(error) = &error {
                eprintln!("poe2companion: evaluate.input: {error}");
            }
            self.input_error = error;
        }
        if drawable
            && self.panel_visible()
            && !self.interaction.has_modal()
            && (self.model.loading || self.model.predicting)
            && self.last_animation.elapsed() >= Duration::from_millis(70)
        {
            self.last_animation = Instant::now();
            dirty |= self.view.has_animated_ink();
        }
        if self.panel_visible() && !self.interaction.has_modal() {
            if self.interaction.menu == Some(Menu::Session) {
                let recap = self
                    .receipts
                    .borrow()
                    .as_ref()
                    .and_then(|receipt| receipt.recap(observation.as_ref()?, crate::now_ms()));
                if self.interaction.recap != recap {
                    if recap.is_none() {
                        self.interaction.confirm_reset = false;
                        if matches!(self.interaction.recap_page, panel::RecapPage::Areas(_)) {
                            self.interaction.recap_page = panel::RecapPage::Summary;
                        }
                    }
                    self.interaction.recap = recap;
                    dirty = true;
                }
                if matches!(self.interaction.recap_page, panel::RecapPage::Trades(_))
                    && let Some(request) = self.model.offers.ledger.request(now)
                {
                    if self
                        .worker
                        .submit(Job::SessionRates(request.clone()))
                        .is_err()
                    {
                        self.model.offers.ledger.priced(request, Vec::new(), now);
                    }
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
            && !self.interaction.has_modal()
            && self.interaction.waiting_for_hint()
            && self.hover_since.elapsed() >= Duration::from_millis(600)
        {
            self.interaction.tooltip = true;
            dirty = true;
        }
        if drawable && self.panel_visible() && self.interaction.focus.is_some() {
            dirty |= self.view.editor.tick();
        }
        self.worker.retain_listings(self.model.generation);
        SceneRequest::when(dirty)
    }
    fn input(&mut self, event: Input) -> SceneRequest {
        let physical = |x: f64, y: f64| (x * self.dpr as f64, y * self.dpr as f64);
        match event {
            Input::FocusLost => {
                self.cancel_wheel();
                if let Some(editor) = self.interaction.keymap.as_mut() {
                    editor.listening = None;
                }
                self.cancel_pointer_session();
                self.return_focus_requested = false;
                if cfg!(debug_assertions) {
                    eprintln!("poe2companion: evaluate.focus_lost");
                }
                self.presentation.blur();
                self.focus.invalidate();
                // A reply editor stays open when the game takes the keyboard
                // back, just like the standalone command preset editor.
                if self.interaction.replies.is_none() {
                    self.interaction.close_popup();
                }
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
                if let Some(drag) = &mut self.interaction.offer_drag {
                    return SceneRequest::when(drag.update(x, y));
                }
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
                    if let Some(editor) = self.interaction.keymap.as_mut() {
                        editor.position = next;
                    } else if let Some(editor) = self.interaction.presets.as_mut() {
                        editor.position = next;
                    } else if let Some(notes) = self.interaction.notes.as_mut() {
                        notes.position = next;
                    } else if let Some(editor) = self.interaction.profiles.as_mut() {
                        editor.position = next;
                    } else if let Some(market) = self.interaction.market.as_mut() {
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
                let field = hit.filter(|&t| self.interaction.can_focus(t, &self.model));
                if field.is_none() {
                    self.interaction.focus = None;
                    self.interaction.selecting = false;
                }
                if hit == Some(Target::Offer(super::offers::Action::Drag)) {
                    self.view
                        .grab_offer_window(&mut self.interaction, (x, y), &self.gate);
                } else if hit == Some(Target::Drag) {
                    self.interaction.drag = Some((x, y, self.view.bounds.x, self.view.bounds.y));
                } else if hit == Some(Target::ResultsScrollbar) {
                    self.view.grab_listings(&mut self.interaction, y);
                } else if let Some(target) = field {
                    if self.interaction.focus == Some(target) {
                        self.view.edit_click(target, x, shift);
                        self.interaction.selecting = true;
                    } else if self.begin_edit(
                        target,
                        !matches!(target, Target::NoteField(_) | Target::PresetField(_)),
                    ) {
                        if matches!(target, Target::NoteField(_) | Target::PresetField(_)) {
                            self.view.edit_click(target, x, shift);
                        }
                        self.interaction.selecting = true;
                    }
                } else if let Some(hit) = hit {
                    self.click(hit);
                }
            }
            Input::Release => {
                if let Some(drag) = self.interaction.offer_drag.take()
                    && let Some(position) = drag.pending
                {
                    self.change_trade_window(super::offers::window::Change::Move(position));
                }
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
                if self.interaction.offer_drag.is_some() {
                    return SceneRequest::Idle;
                }
                if self.interaction.notes.is_some() {
                    let changed = self.view.scroll_notes(&mut self.interaction, amount);
                    return SceneRequest::when(changed);
                }
                match self.view.hit(x, y) {
                    Some(Target::Offer(_)) if self.interaction.hud.offers => {
                        return SceneRequest::when(self.view.scroll_offers(
                            &mut self.interaction,
                            &mut self.model.offers,
                            amount,
                        ));
                    }
                    Some(Target::ProfileEditor(ProfileAction::Bound { upper, .. })) => {
                        let delta = (-amount * if shift { 5.0 } else { 1.0 })
                            .round()
                            .clamp(-50., 50.) as i8;
                        if delta != 0 {
                            self.profile_action(ProfileAction::Bound { upper, delta });
                        }
                    }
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
                        | Target::StatMin(_)
                        | Target::StatMax(_)
                        | Target::StockMin
                        | Target::StockMax
                        | Target::GroupMin
                        | Target::GroupMax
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
                            if matches!(
                                target,
                                Target::StockMin
                                    | Target::StockMax
                                    | Target::GroupMin
                                    | Target::GroupMax
                            ) {
                                let next = (value - amount * if shift { 5. } else { 1. }).round();
                                *field = if next <= 0. {
                                    String::new()
                                } else {
                                    evaluate_model::number(next)
                                };
                            } else {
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
            Input::CopyFailed => {
                if (self.interaction.hud.offers || self.interaction.menu == Some(Menu::Offers))
                    && self.model.offers.copied.take().is_some()
                {
                    self.model.offers.error = Some("Could not copy to the clipboard".into());
                }
                if let Some(editor) = &mut self.interaction.presets {
                    editor.copied = None;
                    editor.error = Some("Could not copy to the clipboard".into());
                }
                if let Some(market) = &mut self.interaction.market
                    && let Some(links) = &mut market.links
                {
                    links.copied = false;
                    market.error = Some("Could not copy to the clipboard".into());
                }
            }
            Input::PasteTooLarge => {
                if let Some(editor) = &mut self.interaction.replies {
                    editor.error = Some("Reply too long".into());
                }
                if let Some(editor) = &mut self.interaction.presets {
                    editor.error = Some("Clipboard text is too long".into());
                }
                if let Some(notes) = &mut self.interaction.notes {
                    notes.error = Some("Clipboard text is too long".into());
                }
                if self.interaction.focus == Some(Target::TradeUrl)
                    && let Some(market) = &mut self.interaction.market
                {
                    market.error = Some("Trade link or share code is too long".into());
                }
            }
            Input::Paste(text) if self.interaction.focus == Some(Target::TradeUrl) => {
                let text = text.trim();
                if text.starts_with("exile-market:") {
                    self.request_link(Ok(serde_json::json!({"op":"market_share","code":text})));
                } else if text.len() > 16384 {
                    if let Some(market) = &mut self.interaction.market {
                        market.error = Some("Trade link is too long".into());
                    }
                } else {
                    self.insert_text(text)
                }
            }
            Input::Paste(text) => {
                if let Some(Target::NoteField(NoteField::Line(row))) = self.interaction.focus
                    && self
                        .interaction
                        .notes
                        .as_ref()
                        .is_some_and(|n| !n.draft.image)
                {
                    self.paste_lines(row, &text);
                } else {
                    self.insert_text(&text);
                }
            }
            Input::Cut => {
                if self.interaction.focus.is_some() && self.view.editor.delete_selection() {
                    self.sync_editor();
                }
            }
            Input::Key {
                symbol,
                control,
                alt,
                shift,
                ..
            } if self.interaction.keymap.is_some() => {
                self.capture_key(Chord::new(symbol, control, alt, shift))
            }
            Input::Key {
                symbol,
                text,
                control,
                alt,
                shift,
            } if self.interaction.presets.is_some() => {
                self.preset_key(symbol, control, alt, shift, text.as_deref())
            }
            Input::Key {
                symbol,
                text,
                control,
                alt,
                shift,
            } if self.interaction.notes.is_some() => {
                self.note_key(symbol, control, shift, alt, text.as_deref())
            }
            Input::Key {
                symbol,
                text,
                control,
                alt,
                shift,
            } => {
                let action = self
                    .preferences
                    .keys
                    .owner(Chord::new(symbol, control, alt, shift));
                match symbol {
                    _ if action == Some(Shortcut::Evaluate) => {
                        self.activate_requested = Some(ItemAction::Evaluate)
                    }
                    _ if action == Some(Shortcut::Inspect) => {
                        self.activate_requested = Some(ItemAction::Inspect)
                    }
                    _ if action == Some(Shortcut::Market) => {
                        self.toggle_market();
                    }
                    F9 if !control && !alt && !shift => {
                        self.toggle_settings();
                    }
                    0xff1b => self.escape(),
                    0xff0d | 0xff8d if self.interaction.focus == Some(Target::ReplyField) => {
                        self.reply_action(ReplyAction::Save);
                    }
                    0xff0d | 0xff8d if self.interaction.profiles.is_some() => {
                        self.interaction.focus = None;
                        self.return_focus_requested = self.presentation.keyboard;
                    }
                    0xff0d | 0xff8d if self.interaction.market.is_some() => {
                        if self.interaction.focus == Some(Target::TradeUrl) {
                            self.market_action(MarketAction::ImportLink);
                        } else if self.interaction.focus == Some(Target::MarketName)
                            && let Some(action) = self
                                .interaction
                                .market
                                .as_ref()
                                .and_then(|m| m.name_action())
                        {
                            self.market_action(action);
                        }
                    }
                    0xff52 | 0xff54
                        if matches!(
                            self.interaction.focus,
                            Some(Target::ItemName | Target::StatName)
                        ) =>
                    {
                        if let Some(finder) = &mut self.model.finder {
                            finder.step(if symbol == 0xff52 { -1 } else { 1 });
                            self.interaction.hover = None;
                        }
                    }
                    0xff0d | 0xff8d
                        if matches!(
                            self.interaction.focus,
                            Some(Target::ItemName | Target::StatName)
                        ) =>
                    {
                        if let Some(finder) = &self.model.finder {
                            if finder.selected().is_some() && finder.stat_text.is_none() {
                                self.begin_edit(Target::MaxPrice, true);
                            } else {
                                self.click(Target::Suggestion(finder.cursor));
                            }
                        }
                    }
                    0xff0d | 0xff8d
                        if self.model.finder.is_some()
                            && matches!(
                                self.interaction.focus,
                                Some(
                                    Target::MinPrice
                                        | Target::MaxPrice
                                        | Target::StockMin
                                        | Target::StockMax
                                        | Target::StatMin(_)
                                        | Target::StatMax(_)
                                        | Target::GroupMin
                                        | Target::GroupMax
                                        | Target::LevelMinimum
                                        | Target::LevelMaximum
                                )
                            ) =>
                    {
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
                        if self.interaction.menu.is_some() || self.interaction.has_modal() {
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
                }
            }
        }
        // Keep the panel mapped until the compositor confirms keyboard release.
        if self.keyboard_interactive() {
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
