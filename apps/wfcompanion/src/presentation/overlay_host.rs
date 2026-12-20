use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use retinue_ui::presentation_buffers::{Buffers, buffer_size};
use retinue_ui::surface::PublishedCursor;
use serde_json::Value;
use smithay_client_toolkit::compositor::{CompositorHandler, CompositorState, Region};
use smithay_client_toolkit::delegate_compositor;
use smithay_client_toolkit::delegate_layer;
use smithay_client_toolkit::delegate_output;
use smithay_client_toolkit::delegate_pointer;
use smithay_client_toolkit::delegate_registry;
use smithay_client_toolkit::delegate_seat;
use smithay_client_toolkit::delegate_shm;
use smithay_client_toolkit::output::{OutputHandler, OutputState};
use smithay_client_toolkit::reexports::calloop::{EventLoop, LoopSignal};
use smithay_client_toolkit::reexports::calloop_wayland_source::WaylandSource;
use smithay_client_toolkit::registry::{ProvidesRegistryState, RegistryState};
use smithay_client_toolkit::registry_handlers;
use smithay_client_toolkit::seat::pointer::{
    BTN_LEFT, CursorIcon, PointerEvent, PointerEventKind, PointerHandler, ThemeSpec, ThemedPointer,
};
use smithay_client_toolkit::seat::{Capability, SeatHandler, SeatState};
use smithay_client_toolkit::shell::WaylandSurface;
use smithay_client_toolkit::shell::wlr_layer::{
    KeyboardInteractivity, Layer, LayerShell, LayerShellHandler, LayerSurface,
    LayerSurfaceConfigure,
};
use smithay_client_toolkit::shm::{Shm, ShmHandler};
use wayland_client::globals::registry_queue_init;
use wayland_client::protocol::{wl_output, wl_pointer, wl_seat, wl_shm, wl_surface};
use wayland_client::{Connection, QueueHandle};

use super::overlay_model::Presentation;
use super::renderer::{LOADING_FRAME_INTERVAL, Programs, Renderer, SurfaceScene};
use super::screens::{STATUS_HEIGHT, STATUS_INSET, STATUS_WIDTH, StatusParams};
use crate::UiEvent;
use crate::incident;
use crate::presentation::geometry::HitTarget;
use crate::runtime::presentation;
use retinue_frame::surface::{Rejection, mapped::Mapped};
use retinue_ui::focus::GameFocus;
use retinue_ui::layer::OverlayLayerState;
use retinue_ui::presentation_buffers::mapped::{MappedIssue, SurfaceInk};
use retinue_ui::schedule::Deadlines;

const STATUS_SURFACE_WIDTH: u32 = STATUS_WIDTH + STATUS_INSET;
const STATUS_SURFACE_HEIGHT: u32 = STATUS_HEIGHT + STATUS_INSET;
const DEBUG_HUD: bool = cfg!(debug_assertions);

pub(crate) fn run(
    events: &presentation::Receiver,
    relic: crate::relic::Sender,
    daemon: crate::daemon::OutboundSender,
    shortcut: crate::shortcut::Controller,
    stopping: Arc<AtomicBool>,
    reload: retinue_client::reload::Gate,
) -> Result<(), Box<dyn std::error::Error>> {
    let connection = Connection::connect_to_env()?;
    let (globals, event_queue) = registry_queue_init(&connection)?;
    let queue_handle = event_queue.handle();
    let mut event_loop: EventLoop<Overlay> = EventLoop::try_new()?;
    WaylandSource::new(connection.clone(), event_queue).insert(event_loop.handle())?;
    let focus = GameFocus::new("steam_app_230410");

    let compositor = CompositorState::bind(&globals, &queue_handle)?;
    let layer_shell = LayerShell::bind(&globals, &queue_handle)?;
    let shm = Shm::bind(&globals, &queue_handle)?;
    let surface = compositor.create_surface(&queue_handle);
    let layer = layer_shell.create_layer_surface(
        &queue_handle,
        surface,
        Layer::Overlay,
        Some(retinue_ui::layer::overlay_namespace(
            "wfcompanion",
            &globals,
        )),
        None,
    );
    apply_layer_state(&layer, false);
    let empty_input_region = Region::new(&compositor)?;
    let interactive_input_region = Region::new(&compositor)?;
    interactive_input_region.add(0, 0, i32::MAX, i32::MAX);
    layer
        .wl_surface()
        .set_input_region(Some(empty_input_region.wl_region()));
    layer.commit();

    let renderer = Renderer::load()?;
    let host = renderer.render_host();
    retinue_ui::drawing::text::prepare_host_fonts(&host);
    let executor = host.executor();
    let loop_signal = event_loop.get_signal();
    let asset_signal = loop_signal.clone();
    let event_signal = loop_signal.clone();
    events.set_waker(Some(Arc::new(move || event_signal.wakeup())));
    let mut overlay = Overlay {
        registry_state: RegistryState::new(&globals),
        seat_state: SeatState::new(&globals, &queue_handle),
        output_state: OutputState::new(&globals, &queue_handle),
        compositor,
        shm,
        layer,
        empty_input_region,
        interactive_input_region,
        themed_pointer: None,
        cursor: PublishedCursor::default(),
        renderer,
        asset_loader: crate::domain::media::Loader::spawn(executor, move || asset_signal.wakeup())?,
        buffers: Buffers::default(),
        width: STATUS_SURFACE_WIDTH,
        height: STATUS_SURFACE_HEIGHT,
        scale: 1,
        configured: false,
        closed: false,
        configure_pending: true,
        mapped: false,
        repaint: Mapped::default(),
        scene_requested: true,
        overlay_enabled: true,
        hud: HudVisibility::for_build(DEBUG_HUD),
        contextual_surface: false,
        warframe_active: false,
        warframe_pid: None,
        connected: false,
        daemon_version: String::from("unknown"),
        player: presentation::PlayerStatus::default(),
        connection_error: None,
        relic_scene: None,
        ducat_scene: None,
        relic_context: None,
        suggestion_dismissed: false,
        last_loading_frame: Instant::now() - LOADING_FRAME_INTERVAL,
        frame_pending: false,
        rendering: None,
        awaiting_slot: None,
        displayed: Programs::default(),
        products: Default::default(),
        render_animation: false,
        interaction: None,
        reload,
        shortcut_scope: false,
        pending_asset_refreshes: crate::domain::media::PendingRefreshes::default(),
        reported_asset_issues: None,
        presentation: Presentation::default(),
        relic,
        daemon,
        shortcut,
        stopping,
        focus,
        loop_signal,
    };

    let result = (|| -> Result<(), Box<dyn std::error::Error>> {
        while !overlay.stopping.load(Ordering::Relaxed) && !overlay.closed {
            overlay.focus.attach(&event_loop.handle());
            overlay.tick(&queue_handle, events);
            let timeout = overlay.dispatch_timeout();
            event_loop.dispatch(timeout, &mut overlay)?;
        }
        if overlay.closed {
            Err("compositor closed overlay surface".into())
        } else {
            Ok(())
        }
    })();
    events.set_waker(None);
    overlay.rendering.take();
    overlay.shortcut.set_enabled(false);
    overlay.unmap();
    result
}

struct Overlay {
    registry_state: RegistryState,
    seat_state: SeatState,
    output_state: OutputState,
    compositor: CompositorState,
    shm: Shm,
    layer: LayerSurface,
    empty_input_region: Region,
    interactive_input_region: Region,
    themed_pointer: Option<ThemedPointer>,
    cursor: PublishedCursor,
    renderer: Renderer,
    asset_loader: crate::domain::media::Loader,
    buffers: Buffers,
    width: u32,
    height: u32,
    scale: i32,
    configured: bool,
    closed: bool,
    configure_pending: bool,
    mapped: bool,
    repaint: Mapped<SurfaceInk>,
    scene_requested: bool,
    overlay_enabled: bool,
    hud: HudVisibility,
    contextual_surface: bool,
    warframe_active: bool,
    warframe_pid: Option<u32>,
    connected: bool,
    daemon_version: String,
    player: presentation::PlayerStatus,
    connection_error: Option<String>,
    relic_scene: Option<(crate::relic::Scene, Option<Instant>, Instant)>,
    ducat_scene: Option<(
        crate::ducats::Scene,
        Instant,
        crate::runtime::session::Session,
    )>,
    relic_context: Option<crate::relic::Context>,
    suggestion_dismissed: bool,
    last_loading_frame: Instant,
    frame_pending: bool,
    rendering: Option<(
        retinue_ui::presentation_buffers::render::RenderJob,
        Option<Programs>,
    )>,
    displayed: Programs,
    awaiting_slot: Option<Programs>,
    products: retinue_frame::sections::SurfaceProducts,
    render_animation: bool,
    interaction: Option<retinue_client::reload::Interaction>,
    reload: retinue_client::reload::Gate,
    shortcut_scope: bool,
    pending_asset_refreshes: crate::domain::media::PendingRefreshes,
    reported_asset_issues: Option<Vec<Value>>,
    presentation: Presentation,
    relic: crate::relic::Sender,
    daemon: crate::daemon::OutboundSender,
    shortcut: crate::shortcut::Controller,
    stopping: Arc<AtomicBool>,
    focus: GameFocus,
    loop_signal: LoopSignal,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum HudVisibility {
    Startup,
    Shown,
    Hidden,
}

impl HudVisibility {
    fn for_build(debug: bool) -> Self {
        if debug { Self::Startup } else { Self::Hidden }
    }

    fn visible(self) -> bool {
        self != Self::Hidden
    }

    fn set_visible(&mut self, visible: bool) {
        *self = if visible { Self::Shown } else { Self::Hidden };
    }

    fn observe_phase(&mut self, phase: Option<&str>) -> bool {
        if *self == Self::Startup && phase == Some("game") {
            *self = Self::Hidden;
            true
        } else {
            false
        }
    }
}

impl Overlay {
    fn report_asset_issues(&mut self, issues: Vec<Value>) {
        if self.reported_asset_issues.as_ref() == Some(&issues) {
            return;
        }
        for issue in &issues {
            if self
                .reported_asset_issues
                .as_ref()
                .is_none_or(|previous| !previous.contains(issue))
            {
                incident::warn(
                    "overlay.asset_decode_failed",
                    format!("id={} error={}", issue["identity"], issue["reason"]),
                );
            }
        }
        crate::daemon::report_diagnostics(&self.daemon, issues.clone());
        self.reported_asset_issues = Some(issues);
    }

    fn dispatch_timeout(&mut self) -> Option<Duration> {
        let mut deadlines = Deadlines::default();
        deadlines.control(Some(self.focus.deadline()));
        deadlines.control(
            self.relic_scene
                .as_ref()
                .and_then(|(_, expires, _)| *expires),
        );
        deadlines.control(self.ducat_scene.as_ref().map(|(_, expires, _)| *expires));
        if self.loading_active() {
            deadlines.visual(Some(self.last_loading_frame + LOADING_FRAME_INTERVAL));
        }
        deadlines.timeout(Instant::now(), self.animation_drawable())
    }

    fn animation_drawable(&mut self) -> bool {
        self.mapped
            && self.configured
            && !self.frame_pending
            && self.rendering.is_none()
            && self.buffers.drawable()
    }

    fn loading_active(&self) -> bool {
        self.overlay_enabled
            && self.warframe_active
            && self
                .relic_scene
                .as_ref()
                .is_some_and(|(scene, _, _)| matches!(scene, crate::relic::Scene::Reading))
    }

    fn request_scene(&mut self) {
        self.awaiting_slot = None;
        self.scene_requested = true;
    }

    // A newer scene revokes an in-flight publication, not the worker's lease.
    // Pure animation and asset refresh requests must not starve presentation.
    fn replace_scene(&mut self) {
        if let Some((_, candidate)) = &mut self.rendering {
            *candidate = None;
        }
        self.request_scene();
    }

    fn tick(&mut self, queue_handle: &QueueHandle<Self>, events: &presentation::Receiver) {
        let toggle = self.apply_events(events);
        self.expire_scene();
        if self
            .ducat_scene
            .as_ref()
            .is_some_and(|(_, expires, session)| {
                Instant::now() >= *expires || !session.is_current()
            })
        {
            self.ducat_scene = None;
            self.replace_scene();
        }
        if let Some(assets) = self.asset_loader.poll() {
            self.report_asset_issues(assets.issues.clone());
            self.renderer.install_scene_assets(assets);
            self.request_scene();
        }
        self.update_focus();
        self.sync_shortcut_scope();
        if toggle {
            self.set_interaction(self.interaction.is_none());
        }
        self.animate_loading();
        self.sync_surface(queue_handle);
    }

    fn apply_events(&mut self, events: &presentation::Receiver) -> bool {
        let mut toggle = false;
        for event in events.drain(32) {
            match event {
                UiEvent::Connected(version) => {
                    self.connected = true;
                    self.connection_error = None;
                    self.daemon_version = version;
                    self.request_scene();
                }
                UiEvent::Disconnected(error) => {
                    self.connected = false;
                    self.connection_error = Some(error);
                    self.request_scene();
                }
                UiEvent::Player(player) => {
                    if self.hud.observe_phase(player.phase.as_deref()) {
                        incident::info("overlay.hud", "visible=false reason=game_started");
                    }
                    if player.pid != self.warframe_pid {
                        self.replace_scene();
                    }
                    self.warframe_pid = player.pid;
                    self.player = player;
                    self.request_scene();
                }
                UiEvent::AssetRefreshed(refresh) => {
                    let applied = self
                        .relic_scene
                        .as_mut()
                        .and_then(|(scene, _, _)| scene.apply_asset_refresh(&refresh));
                    match applied {
                        Some(changed) => {
                            if changed {
                                let scene = &self.relic_scene.as_ref().unwrap().0;
                                self.asset_loader.request(scene.clone());
                                self.request_scene();
                            }
                        }
                        None => {
                            self.pending_asset_refreshes.insert(refresh);
                        }
                    }
                }
                UiEvent::OverlayVisible(visible) => {
                    self.overlay_enabled = visible;
                    incident::info("overlay.visibility", format!("enabled={visible}"));
                    self.replace_scene();
                }
                UiEvent::HudVisible(visible) => {
                    self.hud.set_visible(visible);
                    incident::info("overlay.hud", format!("visible={visible}"));
                    self.replace_scene();
                }
                UiEvent::DucatScene {
                    session,
                    scene,
                    expires,
                } => {
                    if !session.is_current() {
                        continue;
                    }
                    let scene = scene.filter(|_| Instant::now() < expires);
                    if self.ducat_scene.as_ref().map(|(scene, _, _)| scene) != scene.as_ref() {
                        self.replace_scene();
                    }
                    self.ducat_scene = scene.map(|scene| (scene, expires, session));
                }
                UiEvent::RelicScene {
                    context,
                    mut scene,
                    deadline,
                } => {
                    if !context.is_current()
                        || self
                            .relic_context
                            .as_ref()
                            .is_none_or(|current| current.generation != context.generation)
                    {
                        continue;
                    }
                    if self.suggestion_dismissed
                        && matches!(scene, crate::relic::Scene::Suggestions(_))
                    {
                        incident::info("overlay.scene_late", "kind=suggestions dismissed=true");
                        continue;
                    }
                    if !matches!(scene, crate::relic::Scene::Suggestions(_)) {
                        self.suggestion_dismissed = false;
                    }
                    let now = Instant::now();
                    if !scene_deadline_is_current(deadline, now) {
                        incident::info(
                            "overlay.scene_late",
                            format!("kind={}", scene_name(&scene)),
                        );
                        continue;
                    }
                    let started = self
                        .relic_scene
                        .as_ref()
                        .filter(|(_, current_deadline, _)| *current_deadline == deadline)
                        .map_or(now, |(_, _, started)| *started);
                    let updates_current_suggestions =
                        matches!(scene, crate::relic::Scene::Suggestions(_))
                            && self.relic_scene.as_ref().is_some_and(
                                |(current, current_deadline, _)| {
                                    *current_deadline == deadline
                                        && matches!(current, crate::relic::Scene::Suggestions(_))
                                },
                            );
                    incident::info(
                        "overlay.scene",
                        deadline.map_or_else(
                            || format!("kind={} persistent=true", scene_name(&scene)),
                            |expires| {
                                format!(
                                    "kind={} remaining_ms={}",
                                    scene_name(&scene),
                                    expires.saturating_duration_since(now).as_millis()
                                )
                            },
                        ),
                    );
                    self.pending_asset_refreshes.apply(&mut scene);
                    self.asset_loader.request(scene.clone());
                    if matches!(scene, crate::relic::Scene::Suggestions(_))
                        && !updates_current_suggestions
                    {
                        self.presentation.reset_suggestions();
                    }
                    self.relic_scene = Some((scene, deadline, started));
                    self.replace_scene();
                }
                UiEvent::RelicStart(context) => {
                    if !context.is_current() {
                        continue;
                    }
                    self.relic_context = Some(context);
                    self.relic_scene = None;
                    self.asset_loader.request(crate::relic::Scene::Reading);
                    self.suggestion_dismissed = false;
                    self.replace_scene();
                }
                UiEvent::RelicDismiss => {
                    if self
                        .relic_context
                        .as_ref()
                        .is_none_or(|context| !context.is_current())
                    {
                        incident::info("overlay.scene", "kind=dismissed");
                        self.relic_scene = None;
                        self.relic_context = None;
                        self.asset_loader.request(crate::relic::Scene::Reading);
                        self.replace_scene();
                    }
                }
                UiEvent::InteractionToggle => toggle = !toggle,
            }
        }
        toggle
    }

    fn expire_scene(&mut self) {
        if self
            .relic_scene
            .as_ref()
            .is_some_and(|(_, expires, _)| expires.is_some_and(|expires| Instant::now() >= expires))
            || (self.relic_scene.is_some()
                && self
                    .relic_context
                    .as_ref()
                    .is_some_and(|context| !context.is_current()))
        {
            incident::info("overlay.scene_expired", "relic");
            self.relic_scene = None;
            self.asset_loader.request(crate::relic::Scene::Reading);
            self.replace_scene();
        }
    }

    fn animate_loading(&mut self) {
        if !self.loading_active() {
            self.frame_pending = false;
            return;
        }
        if self.animation_drawable() && self.last_loading_frame.elapsed() >= LOADING_FRAME_INTERVAL
        {
            self.last_loading_frame = Instant::now();
            self.request_scene();
        }
    }

    fn update_focus(&mut self) {
        let active = self.focus.sample(self.warframe_pid).is_some();
        if active != self.warframe_active {
            self.warframe_active = active;
            incident::info("overlay.focus", format!("warframe_active={active}"));
            self.replace_scene();
        }
    }

    fn interaction_allowed(&self) -> bool {
        self.overlay_enabled
            && self.warframe_active
            && self.relic_scene.as_ref().is_some_and(|(scene, _, _)| {
                matches!(
                    scene,
                    crate::relic::Scene::Rewards(_) | crate::relic::Scene::Suggestions(_)
                )
            })
    }

    fn sync_shortcut_scope(&mut self) {
        let enabled = self.interaction_allowed();
        if enabled != self.shortcut_scope {
            self.shortcut_scope = enabled;
            self.shortcut.set_enabled(enabled);
        }
        if !enabled {
            self.set_interaction(false);
        }
    }

    fn set_interaction(&mut self, active: bool) {
        let active = active && self.interaction_allowed();
        if active == self.interaction.is_some() {
            return;
        }
        if active {
            let Some(hold) = self.reload.try_interaction() else {
                return;
            };
            self.interaction = Some(hold);
        } else {
            self.renderer.cancel_pointer();
            self.interaction = None;
        }
        self.presentation.interaction_changed();
        self.layer.wl_surface().set_input_region(Some(if active {
            self.interactive_input_region.wl_region()
        } else {
            self.empty_input_region.wl_region()
        }));
        self.layer.commit();
        incident::info("overlay.interaction", format!("active={active}"));
        self.request_scene();
    }

    fn update_pointer(&mut self, connection: &Connection, position: (f64, f64)) {
        let hovered = self.renderer.move_pointer(position) == Some(HitTarget::Close);
        if self.presentation.set_close_hovered(hovered) {
            self.request_scene();
        }
        if let Some(pointer) = self.themed_pointer.as_ref() {
            let icon = if hovered {
                CursorIcon::Pointer
            } else {
                CursorIcon::Default
            };
            self.cursor
                .publish(icon, |icon| pointer.set_cursor(connection, icon));
        }
    }

    fn hit_target(&self, target: HitTarget, position: (f64, f64)) -> bool {
        let hit = self.renderer.hit(position);
        hit == Some(target) || (target == HitTarget::Content && hit.is_some())
    }

    fn scroll_suggestions(&mut self, delta: f64) {
        let Some(item_count) = self.relic_scene.as_ref().and_then(|(scene, _, _)| {
            let crate::relic::Scene::Suggestions(suggestions) = scene else {
                return None;
            };
            Some(suggestions.items.len())
        }) else {
            return;
        };
        if self.presentation.scroll_suggestions(item_count, delta) {
            self.request_scene();
        }
    }

    fn dismiss_suggestions(&mut self) {
        if self
            .relic_scene
            .as_ref()
            .is_some_and(|(scene, _, _)| matches!(scene, crate::relic::Scene::Suggestions(_)))
        {
            incident::info("overlay.scene", "kind=closed");
            self.suggestion_dismissed = true;
            if let Some(context) = &self.relic_context {
                context.cancel();
                let _ = self.relic.send(crate::relic::Trigger::DismissSuggestions {
                    generation: context.generation,
                });
            }
            self.relic_scene = None;
            self.set_interaction(false);
            self.replace_scene();
        }
    }

    fn sync_surface(&mut self, queue_handle: &QueueHandle<Self>) {
        if !self.warframe_active || !self.overlay_enabled {
            self.awaiting_slot = None;
            self.unmap();
            self.finish_render(queue_handle, false);
            return;
        }
        let scene_visible =
            self.overlay_enabled && (self.relic_scene.is_some() || self.ducat_scene.is_some());
        let status_visible = self.overlay_enabled && self.hud.visible();
        let contextual = contextual_surface_required(
            self.overlay_enabled,
            scene_visible,
            status_visible,
            self.contextual_surface,
        );
        if self.sync_geometry(contextual) {
            return;
        }
        let should_draw = status_visible || scene_visible || contextual;
        self.finish_render(queue_handle, should_draw && self.configured);
        if !self.configured {
            if needs_remap_configure(should_draw, self.configure_pending) {
                apply_layer_state(&self.layer, self.contextual_surface);
                self.layer.commit();
                self.configure_pending = true;
                incident::info("overlay.remap_requested", "waiting for configure");
            }
            return;
        }
        if should_draw {
            if self.scene_requested
                || self.repaint.is_dirty()
                || !self.mapped
                || self.awaiting_slot.is_some()
            {
                self.draw();
            }
        } else if self.mapped {
            self.unmap();
        }
    }

    fn sync_geometry(&mut self, contextual: bool) -> bool {
        if self.contextual_surface == contextual {
            return false;
        }
        self.contextual_surface = contextual;
        apply_layer_state(&self.layer, contextual);
        self.layer.commit();
        self.configured = false;
        self.configure_pending = true;
        self.buffers.clear();
        self.awaiting_slot = None;
        self.repaint.reset();
        true
    }

    fn unmap(&mut self) {
        if self.mapped {
            self.layer
                .wl_surface()
                .set_input_region(Some(self.empty_input_region.wl_region()));
            self.layer.wl_surface().attach(None, 0, 0);
            self.layer.commit();
            self.buffers.clear();
            self.awaiting_slot = None;
            self.repaint.reset();
            self.configured = false;
            self.configure_pending = false;
            self.mapped = false;
            self.displayed = Programs::default();
            self.products = Default::default();
            self.renderer.publish_controls(None);
            self.frame_pending = false;
            self.request_scene();
            incident::info("overlay.unmapped", "surface detached");
        }
    }

    fn draw(&mut self) {
        if self.rendering.is_some() {
            return;
        }
        let scale = self.scale.max(1) as u32;
        let Ok((width, height)) = buffer_size((self.width, self.height), scale) else {
            incident::error("overlay.render_failed", "surface dimensions overflow");
            return;
        };
        let recorded = if self.awaiting_slot.is_some() {
            if !self.buffers.drawable() {
                return;
            }
            self.awaiting_slot.take().unwrap()
        } else {
            let Some(programs) = self.record_scene(width, height, scale) else {
                return;
            };
            programs
        };
        self.issue(recorded, (width, height));
    }

    fn record_scene(&mut self, width: u32, height: u32, scale: u32) -> Option<Programs> {
        let scene_visible =
            self.overlay_enabled && self.relic_scene.is_some() && self.warframe_active;
        let status_visible = self.overlay_enabled
            && self.hud.visible()
            && self.warframe_active
            && (DEBUG_HUD || !scene_visible);
        let status = status_visible.then(|| {
            let origin = STATUS_INSET;
            let daemon = if DEBUG_HUD {
                format!("DEV | {}", self.daemon_summary())
            } else {
                self.daemon_summary()
            };
            let detail = if DEBUG_HUD {
                self.debug_summary()
            } else {
                "retinue warframe companion hud hide".to_owned()
            };
            (origin, daemon, self.player_summary(), detail)
        });
        let loading_elapsed = self
            .relic_scene
            .as_ref()
            .filter(|_| scene_visible)
            .map(|(_, _, started)| started.elapsed());
        if let Some((scene, _, _)) = self.relic_scene.as_ref().filter(|_| scene_visible) {
            match self.renderer.prepare_relic_layout(
                (width, height),
                scale,
                scene,
                self.presentation.view(self.interaction.is_some()),
            ) {
                Ok(true) => self.request_scene(),
                Ok(false) => {}
                Err(error) => {
                    incident::error("overlay.render_failed", error);
                    return None;
                }
            }
        }
        let animation_bounds = if scene_visible {
            self.renderer
                .frame()
                .as_ref()
                .and_then(|cache| cache.output.animation_bounds)
        } else {
            None
        };
        let scene = if scene_visible {
            SurfaceScene::Relic(
                loading_elapsed.unwrap_or_default(),
                self.presentation.close_hovered(),
            )
        } else if self.overlay_enabled
            && self.warframe_active
            && let Some((scene, _, _)) = &self.ducat_scene
        {
            SurfaceScene::Ducats(scene)
        } else {
            SurfaceScene::Empty
        };
        let status = status
            .as_ref()
            .map(|(origin, daemon, player, detail)| StatusParams {
                scale,
                origin: (*origin, *origin),
                daemon,
                player,
                detail,
            });
        let recorded = match self
            .renderer
            .programs((width, height), scene, status, &self.displayed)
        {
            Ok(recorded) => recorded,
            Err(error) => {
                incident::error("overlay.render_failed", error);
                return None;
            }
        };
        self.render_animation = animation_bounds.is_some();
        Some(recorded)
    }

    fn issue(&mut self, recorded: Programs, size: (u32, u32)) {
        let scene = SurfaceInk(recorded.root.clone(), [0; 4]);
        let Some(bind) = self.repaint.resolve(size, scene, SurfaceInk::changes) else {
            self.scene_requested = false;
            if self.mapped {
                recorded.accept(&self.displayed, &mut self.renderer);
                self.displayed = recorded;
            }
            return;
        };
        let index = match self
            .buffers
            .acquire(&self.shm, size, wl_shm::Format::Argb8888, false)
        {
            Ok(Some(index)) => index,
            Ok(None) => {
                self.awaiting_slot = Some(recorded);
                self.scene_requested = false;
                return;
            }
            Err(error) => {
                incident::error("overlay.render_failed", error);
                return;
            }
        };
        let Some(lease) = self.buffers.detach(index) else {
            return;
        };
        let plan = bind(index);
        self.scene_requested = false;
        let host = self.renderer.render_host();
        let signal = self.loop_signal.clone();
        let wake: retinue_render::Wake = Arc::new(move || signal.wakeup());
        match MappedIssue::submit(
            &self.repaint,
            plan,
            lease,
            &host,
            self.renderer.render_threads(),
            &self.products,
            wake,
        ) {
            Ok(job) => {
                self.rendering = Some((job, Some(recorded)));
            }
            Err(error) => {
                self.repaint.retry();
                incident::error("overlay.render_failed", error);
            }
        }
    }

    fn finish_render(&mut self, queue_handle: &QueueHandle<Self>, visible: bool) {
        let Some(result) = self.rendering.as_mut().and_then(|(job, _)| job.poll()) else {
            return;
        };
        let (_, candidate) = self.rendering.take().unwrap();
        let rendered = match result {
            Ok(rendered) => rendered,
            Err(error) => {
                self.repaint.retry();
                incident::error("overlay.render_failed", error);
                return;
            }
        };
        let Some(buffer_index) = self.buffers.restore(rendered.lease) else {
            return;
        };
        let plan = rendered.submission;
        let Some(candidate) = candidate.filter(|_| visible) else {
            self.repaint.retry();
            return;
        };
        let was_mapped = self.mapped;
        let frame_callback = self.render_animation && !self.frame_pending;
        let surface = self.layer.wl_surface();
        let Ok(size) = buffer_size((self.width, self.height), self.scale as u32) else {
            self.repaint.retry();
            return;
        };
        let result = self.repaint.present(plan.frame, |change| {
            self.buffers
                .present(buffer_index, surface, &change.regions(size), || {
                    if frame_callback {
                        surface.frame(queue_handle, surface.clone());
                    }
                    surface.set_input_region(Some(if self.interaction.is_some() {
                        self.interactive_input_region.wl_region()
                    } else {
                        self.empty_input_region.wl_region()
                    }));
                })
        });
        match result {
            Ok(()) => (),
            Err(Rejection::Obsolete) => return,
            Err(Rejection::Host(error)) => {
                incident::error("overlay.render_failed", error);
                return;
            }
        }
        self.frame_pending |= frame_callback;
        self.mapped = true;
        candidate.accept(&self.displayed, &mut self.renderer);
        self.displayed = candidate;
        if !was_mapped {
            incident::info(
                "overlay.mapped",
                format!(
                    "contextual={} size={}x{} scale={}",
                    self.contextual_surface, self.width, self.height, self.scale
                ),
            );
        }
    }

    fn daemon_summary(&self) -> String {
        let version = &self.daemon_version;
        let state = if self.connected {
            "connected"
        } else {
            "disconnected"
        };
        format!("retinue-daemon {version} - {state}")
    }

    fn player_summary(&self) -> String {
        let phase = self.player.phase.as_deref();
        let pid = self
            .player
            .pid
            .map(|pid| format!(" (pid {pid})"))
            .unwrap_or_default();
        match phase {
            Some("game") => format!("Warframe running{pid}"),
            Some("launcher") => format!("Warframe launcher running{pid}"),
            Some("stopped") => "Warframe stopped".to_owned(),
            _ => "Warframe state pending".to_owned(),
        }
    }

    fn debug_summary(&self) -> String {
        let bridge = self
            .player
            .debug_output_active
            .map_or("?", |active| if active { "on" } else { "off" });
        let debug_lines = self.player.debug_lines;
        let scene = self
            .relic_scene
            .as_ref()
            .map_or("idle", |(scene, _, _)| scene_name(scene));
        format!("DBWIN {bridge} | dbg {debug_lines} | relic {scene}")
    }
}

fn scene_name(scene: &crate::relic::Scene) -> &'static str {
    match scene {
        crate::relic::Scene::Reading => "reading",
        crate::relic::Scene::Rewards(_) => "rewards",
        crate::relic::Scene::Suggestions(_) => "suggestions",
        crate::relic::Scene::Error(_) => "error",
    }
}

fn contextual_surface_required(
    overlay_enabled: bool,
    scene_visible: bool,
    status_visible: bool,
    currently_contextual: bool,
) -> bool {
    overlay_enabled && (scene_visible || (currently_contextual && !status_visible))
}

fn scene_deadline_is_current(deadline: Option<Instant>, now: Instant) -> bool {
    deadline.is_none_or(|deadline| deadline > now)
}

fn needs_remap_configure(should_draw: bool, configure_pending: bool) -> bool {
    should_draw && !configure_pending
}

fn apply_layer_state(layer: &LayerSurface, contextual: bool) {
    let state = if contextual {
        OverlayLayerState::full_output(KeyboardInteractivity::None)
    } else {
        OverlayLayerState::top_left((STATUS_SURFACE_WIDTH, STATUS_SURFACE_HEIGHT))
    };
    state.apply(layer);
}

impl CompositorHandler for Overlay {
    fn scale_factor_changed(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        surface: &wl_surface::WlSurface,
        scale: i32,
    ) {
        if self
            .themed_pointer
            .as_ref()
            .is_some_and(|p| p.surface() == surface)
        {
            self.cursor.invalidate();
        }
        if self.layer.wl_surface() == surface && self.scale != scale {
            self.scale = scale.max(1);
            self.layer.wl_surface().set_buffer_scale(self.scale);
            self.buffers.clear();
            self.awaiting_slot = None;
            self.repaint.reset();
            self.request_scene();
        }
    }

    fn transform_changed(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _surface: &wl_surface::WlSurface,
        _transform: wl_output::Transform,
    ) {
    }

    fn frame(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        surface: &wl_surface::WlSurface,
        _time: u32,
    ) {
        if self.layer.wl_surface() == surface {
            self.frame_pending = false;
        }
    }

    fn surface_enter(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _surface: &wl_surface::WlSurface,
        _output: &wl_output::WlOutput,
    ) {
    }

    fn surface_leave(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _surface: &wl_surface::WlSurface,
        _output: &wl_output::WlOutput,
    ) {
    }
}

impl LayerShellHandler for Overlay {
    fn closed(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _layer: &LayerSurface,
    ) {
        incident::warn("overlay.closed", "compositor closed layer surface");
        self.closed = true;
        self.loop_signal.stop();
    }

    fn configure(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _layer: &LayerSurface,
        configure: LayerSurfaceConfigure,
        _serial: u32,
    ) {
        self.width = if configure.new_size.0 == 0 {
            if self.contextual_surface {
                self.width
            } else {
                STATUS_SURFACE_WIDTH
            }
        } else {
            configure.new_size.0
        };
        self.height = if configure.new_size.1 == 0 {
            if self.contextual_surface {
                self.height
            } else {
                STATUS_SURFACE_HEIGHT
            }
        } else {
            configure.new_size.1
        };
        self.buffers.clear();
        self.awaiting_slot = None;
        self.repaint.reset();
        self.configured = true;
        self.configure_pending = false;
        self.request_scene();
    }
}

impl OutputHandler for Overlay {
    fn output_state(&mut self) -> &mut OutputState {
        &mut self.output_state
    }

    fn new_output(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _output: wl_output::WlOutput,
    ) {
    }

    fn update_output(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _output: wl_output::WlOutput,
    ) {
    }

    fn output_destroyed(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _output: wl_output::WlOutput,
    ) {
    }
}

impl SeatHandler for Overlay {
    fn seat_state(&mut self) -> &mut SeatState {
        &mut self.seat_state
    }

    fn new_seat(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _seat: wl_seat::WlSeat,
    ) {
    }

    fn new_capability(
        &mut self,
        _connection: &Connection,
        queue_handle: &QueueHandle<Self>,
        seat: wl_seat::WlSeat,
        capability: Capability,
    ) {
        if capability == Capability::Pointer && self.themed_pointer.is_none() {
            let surface = self.compositor.create_surface(queue_handle);
            match self.seat_state.get_pointer_with_theme(
                queue_handle,
                &seat,
                self.shm.wl_shm(),
                surface,
                ThemeSpec::default(),
            ) {
                Ok(pointer) => self.themed_pointer = Some(pointer),
                Err(error) => incident::warn("overlay.pointer_failed", error.to_string()),
            }
        }
    }

    fn remove_capability(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _seat: wl_seat::WlSeat,
        capability: Capability,
    ) {
        if capability == Capability::Pointer
            && let Some(pointer) = self.themed_pointer.take()
        {
            self.cursor.invalidate();
            pointer.pointer().release();
        }
    }

    fn remove_seat(
        &mut self,
        _connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _seat: wl_seat::WlSeat,
    ) {
    }
}

impl PointerHandler for Overlay {
    fn pointer_frame(
        &mut self,
        connection: &Connection,
        _queue_handle: &QueueHandle<Self>,
        _pointer: &wl_pointer::WlPointer,
        events: &[PointerEvent],
    ) {
        for event in events {
            if &event.surface != self.layer.wl_surface() {
                continue;
            }
            if matches!(event.kind, PointerEventKind::Enter { .. }) {
                self.cursor.invalidate();
            }
            if self.interaction.is_none() {
                continue;
            }
            match event.kind {
                PointerEventKind::Enter { .. } | PointerEventKind::Motion { .. } => {
                    self.update_pointer(connection, event.position);
                }
                PointerEventKind::Leave { .. } => {
                    self.renderer
                        .pointer(retinue_ui::input::PointerPhase::Leave, event.position);
                    if self.presentation.close_hovered()
                        && self.presentation.set_close_hovered(false)
                    {
                        self.request_scene();
                    }
                    incident::info("overlay.pointer", "left_surface");
                    self.set_interaction(false);
                }
                PointerEventKind::Press { button, .. } if button == BTN_LEFT => {
                    self.update_pointer(connection, event.position);
                    if self.renderer.pointer(
                        retinue_ui::input::PointerPhase::Down(retinue_ui::input::Button::Primary),
                        event.position,
                    ) == Some(HitTarget::Close)
                    {
                        self.dismiss_suggestions();
                    } else if !self.hit_target(HitTarget::Content, event.position) {
                        self.set_interaction(false);
                    }
                }
                PointerEventKind::Release { button, .. } if button == BTN_LEFT => {
                    self.renderer.pointer(
                        retinue_ui::input::PointerPhase::Up(retinue_ui::input::Button::Primary),
                        event.position,
                    );
                }
                PointerEventKind::Axis { vertical, .. } => {
                    self.update_pointer(connection, event.position);
                    if self.hit_target(HitTarget::Scroll, event.position) {
                        self.scroll_suggestions(retinue_ui::surface::wheel_steps(vertical));
                    }
                }
                _ => {}
            }
        }
    }
}

impl ShmHandler for Overlay {
    fn shm_state(&mut self) -> &mut Shm {
        &mut self.shm
    }
}

impl ProvidesRegistryState for Overlay {
    fn registry(&mut self) -> &mut RegistryState {
        &mut self.registry_state
    }

    registry_handlers![OutputState, SeatState];
}

delegate_compositor!(Overlay);
delegate_output!(Overlay);
delegate_pointer!(Overlay);
delegate_seat!(Overlay);
delegate_shm!(Overlay);
delegate_layer!(Overlay);
delegate_registry!(Overlay);

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn debug_hud_hides_once_when_game_starts() {
        let mut hud = HudVisibility::for_build(true);
        for phase in [None, Some("stopped"), Some("launcher")] {
            assert!(!hud.observe_phase(phase));
            assert!(hud.visible());
        }
        assert!(hud.observe_phase(Some("game")));
        assert!(!hud.visible());
        for phase in [Some("game"), None, Some("stopped"), Some("launcher")] {
            assert!(!hud.observe_phase(phase));
            assert!(!hud.visible());
        }
    }

    #[test]
    fn explicit_hud_controls_override_startup_policy() {
        for debug in [false, true] {
            let mut hud = HudVisibility::for_build(debug);
            assert_eq!(hud.visible(), debug);
            hud.set_visible(true);
            assert!(!hud.observe_phase(Some("game")));
            assert!(hud.visible());
            hud.set_visible(false);
            assert!(!hud.observe_phase(Some("game")));
            assert!(!hud.visible());
        }
    }

    #[test]
    fn production_hud_stays_hidden_by_default() {
        let mut hud = HudVisibility::for_build(false);
        for phase in [None, Some("launcher"), Some("game")] {
            assert!(!hud.observe_phase(phase));
            assert!(!hud.visible());
        }
    }

    #[test]
    fn persistent_and_current_scene_updates_are_accepted() {
        let now = Instant::now();
        assert!(scene_deadline_is_current(None, now));
        assert!(scene_deadline_is_current(
            Some(now + Duration::from_secs(1)),
            now
        ));
        assert!(!scene_deadline_is_current(Some(now), now));
    }

    #[test]
    fn overlay_visibility_controls_contextual_surface() {
        assert!(contextual_surface_required(true, true, false, false));
        assert!(contextual_surface_required(true, false, false, true));
        assert!(!contextual_surface_required(true, false, true, true));
        assert!(!contextual_surface_required(true, false, false, false));
        assert!(!contextual_surface_required(false, true, false, true));
    }

    #[test]
    fn unmapped_surface_requests_one_configure_before_drawing() {
        assert!(needs_remap_configure(true, false));
        assert!(!needs_remap_configure(true, true));
        assert!(!needs_remap_configure(false, false));
    }
}
