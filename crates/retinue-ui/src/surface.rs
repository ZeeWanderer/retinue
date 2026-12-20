use crate::Rect;
use crate::presentation_buffers::mapped::{MappedIssue, SurfaceInk};
use crate::schedule::{Deadlines, PingSource};
use retinue_frame::surface::{Rejection, mapped::Mapped};
use retinue_render::damage::Damage;
#[cfg(all(test, feature = "benchmark"))]
mod backpressure;
#[cfg(feature = "benchmark")]
pub mod benchmark;
mod clipboard;
mod cursor;
use crate::layer::OverlayLayerState;
pub use crate::schedule::SceneRequest;
pub use cursor::PublishedCursor;
use smithay_client_toolkit::{
    compositor::{CompositorHandler, CompositorState, Region},
    delegate_compositor, delegate_keyboard, delegate_layer, delegate_output, delegate_pointer,
    delegate_registry, delegate_seat, delegate_shm,
    output::{OutputHandler, OutputState},
    reexports::{
        calloop::{EventLoop, Interest, LoopHandle, Mode, PostAction, generic::Generic},
        calloop_wayland_source::WaylandSource,
    },
    registry::{ProvidesRegistryState, RegistryState},
    registry_handlers,
    seat::{
        Capability, SeatHandler, SeatState,
        keyboard::{KeyEvent, KeyboardHandler, Modifiers, RawModifiers},
        pointer::{
            AxisScroll, CursorIcon, PointerEvent, PointerEventKind, PointerHandler, ThemeSpec,
            ThemedPointer,
        },
    },
    shell::{
        WaylandSurface,
        wlr_layer::{
            KeyboardInteractivity, Layer, LayerShell, LayerShellHandler, LayerSurface,
            LayerSurfaceConfigure,
        },
    },
    shm::{Shm, ShmHandler},
};
use std::{
    os::fd::OwnedFd,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    time::Instant,
};
use wayland_client::{
    Connection, QueueHandle,
    globals::registry_queue_init,
    protocol::{wl_keyboard, wl_output, wl_pointer, wl_seat, wl_shm, wl_surface},
};

#[derive(Clone, Debug)]
pub enum Input {
    Motion(f64, f64),
    Press {
        x: f64,
        y: f64,
        shift: bool,
    },
    Release,
    Scroll {
        x: f64,
        y: f64,
        amount: f64,
        shift: bool,
        alt: bool,
    },
    Key {
        symbol: u32,
        text: Option<String>,
        control: bool,
        alt: bool,
        shift: bool,
    },
    Paste(String),
    PasteTooLarge,
    CopyFailed,
    Cut,
    FocusLost,
    PointerLeave,
}

pub trait Application {
    fn set_waker(&mut self, _wake: retinue_render::Wake) {}
    fn visible(&self) -> bool;
    fn keyboard_interactive(&self) -> bool;
    /// Shortcut capture needs key events rather than clipboard actions.
    fn capture_shortcut(&self) -> bool {
        false
    }
    fn text_cursor(&self) -> bool {
        false
    }
    /// Maximum UTF-8 bytes accepted by the focused field, capped by the host.
    fn paste_limit(&self) -> usize {
        4096
    }
    fn clipboard_text(&self) -> Option<String> {
        None
    }
    /// Consume a copy action from the current primary press, while its serial is valid.
    fn take_pointer_copy(&mut self) -> Option<String> {
        None
    }
    /// Interactive rectangles in buffer pixels, published by preparation.
    fn pointer_regions(&self) -> Vec<Rect>;
    /// Level-triggered sources; tick must drain them even while hidden.
    fn event_fds(&self) -> std::io::Result<Vec<OwnedFd>> {
        Ok(Vec::new())
    }
    fn game_focus(&mut self) -> Option<&mut crate::focus::GameFocus> {
        None
    }
    fn deadlines(&self, now: Instant) -> Deadlines;
    fn tick(&mut self, drawable: bool) -> SceneRequest;
    fn input(&mut self, event: Input) -> SceneRequest;
    /// Prepare candidate ink and input together. Input becomes actionable only on acceptance.
    fn poll_prepare(&mut self, size: (u32, u32), scale: u32)
    -> Result<std::task::Poll<()>, String>;
    fn frame_program(&self) -> Result<Arc<retinue_frame::sections::Sections>, String>;
    fn presented(&mut self) {}
    /// A prepared input change may accompany pixels already on screen.
    fn has_pending_effects(&self) -> bool {
        false
    }
    fn render_host(&self) -> retinue_render::RenderHost;
    #[cfg(feature = "benchmark")]
    fn full_reference(&mut self, _size: (u32, u32)) -> Result<Vec<u8>, String> {
        Err("fixture does not provide an independent reference".into())
    }
    fn render_threads(&self) -> std::num::NonZeroU32 {
        std::num::NonZeroU32::MIN
    }
}

fn surface_rect(rect: Rect, scale: u32) -> Rect {
    Rect {
        x: rect.x / scale,
        y: rect.y / scale,
        width: if rect.width == 0 {
            0
        } else {
            rect.x.saturating_add(rect.width).div_ceil(scale) - rect.x / scale
        },
        height: if rect.height == 0 {
            0
        } else {
            rect.y.saturating_add(rect.height).div_ceil(scale) - rect.y / scale
        },
    }
}

// Keep the hit map ordered and complete. Wayland needs only its footprint.
// Panels and popup backgrounds precede their interior controls.
fn surface_regions(mut rects: Vec<Rect>, scale: u32) -> Vec<Rect> {
    let mut kept = 0;
    for i in 0..rects.len() {
        let r = surface_rect(rects[i], scale);
        if r.width == 0 || r.height == 0 {
            continue;
        }
        let covers = |a: Rect, b: Rect| {
            a.x <= b.x
                && a.y <= b.y
                && a.x.saturating_add(a.width) >= b.x.saturating_add(b.width)
                && a.y.saturating_add(a.height) >= b.y.saturating_add(b.height)
        };
        if rects[..kept].iter().any(|&prev| covers(prev, r)) {
            continue;
        }
        let mut n = 0;
        while n < kept {
            if covers(r, rects[n]) {
                kept -= 1;
                rects[n] = rects[kept];
            } else {
                n += 1;
            }
        }
        rects[kept] = r;
        kept += 1;
    }
    rects.truncate(kept);
    rects.sort_unstable_by_key(|r| (r.x, r.y, r.width, r.height));
    rects
}

/// A Wayland frame may carry several representations of the same movement.
pub fn wheel_steps(axis: AxisScroll) -> f64 {
    if axis.value120 != 0 {
        f64::from(axis.value120) / 120.
    } else if axis.discrete != 0 {
        f64::from(axis.discrete)
    } else {
        axis.absolute / 15.
    }
}

// A candidate can be ready before a backing is writable. A fresh request
// may still publish input-only changes without needing a buffer at all.
fn poll_candidate(
    preparation: &mut crate::schedule::FramePreparation,
    awaiting_slot: &mut bool,
    writable: impl FnOnce() -> bool,
    prepare: impl FnOnce() -> Result<std::task::Poll<()>, String>,
) -> Result<std::task::Poll<()>, String> {
    use std::task::Poll;
    if preparation.waiting() {
        return Ok(Poll::Pending);
    }
    if *awaiting_slot && !preparation.ready() {
        if !writable() {
            return Ok(Poll::Pending);
        }
        *awaiting_slot = false;
        return Ok(Poll::Ready(()));
    }
    *awaiting_slot = false;
    preparation.start();
    let result = prepare()?;
    if result.is_pending() {
        preparation.pending();
    } else {
        preparation.finish();
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn blocked_submission_only_prepares_again_for_new_input_or_layout_completion() {
        use std::task::Poll;
        let mut frame = crate::schedule::FramePreparation::default();
        let mut held = false;
        let count = std::cell::Cell::new(0);
        let prepare = || {
            count.set(count.get() + 1);
            Ok(Poll::Ready(()))
        };
        let blocked = || false;
        assert!(
            poll_candidate(&mut frame, &mut held, blocked, prepare)
                .unwrap()
                .is_ready()
        );
        // Acquisition failed after resolving damage. Incidental wakes must be free.
        held = true;
        for _ in 0..64 {
            frame.request(SceneRequest::Idle);
            assert!(
                poll_candidate(&mut frame, &mut held, blocked, prepare)
                    .unwrap()
                    .is_pending()
            );
        }
        assert_eq!(count.get(), 1);
        assert!(
            poll_candidate(&mut frame, &mut held, || true, prepare)
                .unwrap()
                .is_ready()
        );
        assert!(!held);
        assert_eq!(count.get(), 1);

        held = true;
        frame.request(SceneRequest::Resolve);
        assert!(
            poll_candidate(&mut frame, &mut held, blocked, || Ok(Poll::Pending))
                .unwrap()
                .is_pending()
        );
        assert!(!held);
        assert!(
            poll_candidate(&mut frame, &mut held, || true, prepare)
                .unwrap()
                .is_pending()
        );
        frame.wake();
        assert!(
            poll_candidate(&mut frame, &mut held, blocked, prepare)
                .unwrap()
                .is_ready()
        );
        assert_eq!(count.get(), 2);
    }

    #[test]
    fn wheel_prefers_high_resolution_then_discrete_then_continuous() {
        let mut event = AxisScroll {
            absolute: 4.5,
            discrete: 1,
            value120: 30,
            ..Default::default()
        };
        assert_eq!(wheel_steps(event), 0.25);
        event.value120 = 0;
        assert_eq!(wheel_steps(event), 1.);
        event.discrete = 0;
        assert_eq!(wheel_steps(event), 0.3);
    }

    #[test]
    fn pointer_footprint_keeps_only_panel_and_overhang_in_surface_space() {
        let panel = Rect {
            x: 1,
            y: 0,
            width: 60,
            height: 50,
        };
        let inside = Rect {
            x: 0,
            y: 0,
            width: 21,
            height: 10,
        };
        let menu = Rect {
            x: 40,
            y: 20,
            width: 40,
            height: 10,
        };
        let expected = vec![surface_rect(panel, 2), surface_rect(menu, 2)];
        assert_eq!(
            surface_regions(vec![panel, inside, menu, panel], 2),
            expected
        );
        assert_eq!(surface_regions(vec![menu, inside, panel], 2), expected);
        assert_eq!(surface_regions(vec![inside, panel], 1).len(), 2);
    }

    #[test]
    fn pointer_region_preserves_physical_edges_at_output_scale() {
        let rect = Rect {
            x: 21,
            y: 43,
            width: 201,
            height: 101,
        };
        assert_eq!(surface_rect(rect, 1), rect);
        assert_eq!(
            surface_rect(rect, 2),
            Rect {
                x: 10,
                y: 21,
                width: 101,
                height: 51
            }
        );
        assert_eq!(surface_rect(Rect { width: 0, ..rect }, 2).width, 0);
    }
}

pub fn run(
    name: &str,
    app: Box<dyn Application>,
    stopping: Arc<AtomicBool>,
    wake: PingSource,
) -> Result<(), String> {
    run_inner(
        name,
        app,
        stopping,
        wake,
        #[cfg(feature = "benchmark")]
        None,
    )
    .map_err(|e| e.to_string())
}

#[cfg(feature = "benchmark")]
pub fn run_measured(
    name: &str,
    app: Box<dyn Application>,
    stopping: Arc<AtomicBool>,
    wake: PingSource,
    capture: benchmark::Capture,
    policy: benchmark::Policy,
) -> Result<(), String> {
    run_inner(name, app, stopping, wake, Some((capture, policy))).map_err(|e| e.to_string())
}

/// Wake on readiness; the owning application's next tick drains the descriptor.
pub fn wake_on_readable<T: 'static>(
    handle: &LoopHandle<'_, T>,
    fd: OwnedFd,
) -> Result<smithay_client_toolkit::reexports::calloop::RegistrationToken, Box<dyn std::error::Error>>
{
    Ok(handle.insert_source(
        Generic::new(fd, Interest::READ, Mode::Level),
        |ready, _, _| {
            Ok(if ready.error {
                PostAction::Remove
            } else {
                PostAction::Continue
            })
        },
    )?)
}

struct Session {
    state: Surface,
    events: EventLoop<'static, Surface>,
    qh: QueueHandle<Surface>,
    event_driven: bool,
}

fn connect(
    name: &str,
    mut app: Box<dyn Application>,
    wake: PingSource,
    #[cfg(feature = "benchmark")] measurement: Option<(benchmark::Capture, benchmark::Policy)>,
) -> Result<Session, Box<dyn std::error::Error>> {
    let connection = Connection::connect_to_env()?;
    let (globals, queue) = registry_queue_init(&connection)?;
    crate::drawing::text::prepare_host_fonts(&app.render_host());
    let qh = queue.handle();
    let events: EventLoop<Surface> = EventLoop::try_new()?;
    let (render_wake, render_source) = crate::schedule::make_ping()?;
    events
        .handle()
        .insert_source(render_source, |(), _, _| {})?;
    let (prepare_wake, prepare_source) = crate::schedule::make_ping()?;
    events
        .handle()
        .insert_source(prepare_source, |(), _, state| {
            state.preparation.wake();
        })?;
    app.set_waker(Arc::new(move || prepare_wake.ping()));
    WaylandSource::new(connection.clone(), queue).insert(events.handle())?;
    #[cfg(feature = "benchmark")]
    let event_driven = measurement
        .as_ref()
        .is_none_or(|(_, policy)| policy.wakes());
    #[cfg(not(feature = "benchmark"))]
    let event_driven = true;
    if event_driven {
        events.handle().insert_source(wake, |(), _, _| {})?;
        for fd in app.event_fds()? {
            wake_on_readable(&events.handle(), fd)?;
        }
    }
    let compositor = CompositorState::bind(&globals, &qh)?;
    let shell = LayerShell::bind(&globals, &qh)?;
    let shm = Shm::bind(&globals, &qh)?;
    let layer = shell.create_layer_surface(
        &qh,
        compositor.create_surface(&qh),
        Layer::Overlay,
        Some(crate::layer::overlay_namespace(name, &globals)),
        None,
    );
    OverlayLayerState::full_output(KeyboardInteractivity::None).apply(&layer);
    let empty_region = Region::new(&compositor)?;
    layer
        .wl_surface()
        .set_input_region(Some(empty_region.wl_region()));
    let state = Surface {
        registry: RegistryState::new(&globals),
        seats: SeatState::new(&globals, &qh),
        outputs: OutputState::new(&globals, &qh),
        compositor,
        shm,
        layer,
        pointer: None,
        cursor: PublishedCursor::default(),
        keyboard: None,
        modifiers: Modifiers::default(),
        buffers: crate::presentation_buffers::Buffers::default(),
        size: (0, 0),
        scale: 1,
        configured: false,
        mapped: false,
        keyboard_interactive: false,
        pointer_regions: Vec::new(),
        frame_pending: false,
        preparation: Default::default(),
        awaiting_slot: false,
        rendering: None,
        products: Default::default(),
        render_regions: Vec::new(),
        #[cfg(feature = "benchmark")]
        render_started: None,
        render_wake,
        repaint: Mapped::default(),
        closed: false,
        app,
        clipboard: clipboard::Clipboard::new(&globals, &qh),
        loop_handle: events.handle(),
        #[cfg(feature = "benchmark")]
        measurement: measurement
            .map(|(capture, policy)| benchmark::Measurement::bind(&globals, &qh, capture, policy))
            .transpose()?,
    };
    Ok(Session {
        state,
        events,
        qh,
        event_driven,
    })
}

fn run_inner(
    name: &str,
    app: Box<dyn Application>,
    stopping: Arc<AtomicBool>,
    wake: PingSource,
    #[cfg(feature = "benchmark")] measurement: Option<(benchmark::Capture, benchmark::Policy)>,
) -> Result<(), Box<dyn std::error::Error>> {
    let Session {
        mut state,
        mut events,
        qh,
        event_driven,
    } = connect(
        name,
        app,
        wake,
        #[cfg(feature = "benchmark")]
        measurement,
    )?;
    #[cfg(feature = "benchmark")]
    state.reset_products();
    while !stopping.load(Ordering::Acquire) && !state.closed {
        if event_driven && let Some(focus) = state.app.game_focus() {
            focus.attach(&events.handle());
        }
        let drawable = (!state.mapped || state.drawable()) && state.preparation.can_sample();
        state.preparation.request(state.app.tick(drawable));
        state.expire_clipboard_writes();
        if !state.app.keyboard_interactive() || state.clipboard.expired() {
            state.cancel_paste();
        }
        state.sync_mapping();
        if state.mapped && state.keyboard_interactive != state.app.keyboard_interactive() {
            state.keyboard_interactive = state.app.keyboard_interactive();
            state
                .layer
                .set_keyboard_interactivity(state.keyboard_mode());
            state.layer.commit();
        }
        state.finish_render(&qh)?;
        if state.mapped
            && state.configured
            && (state.repaint.is_dirty() || state.preparation.ready() || state.awaiting_slot)
            && !state.frame_pending
        {
            state.draw()?;
        }
        if stopping.load(Ordering::Acquire) || state.closed {
            break;
        }
        let now = Instant::now();
        let mut deadlines = state.app.deadlines(now);
        deadlines.control(state.clipboard.deadline());
        let timeout = deadlines.timeout(now, state.drawable());
        #[cfg(feature = "benchmark")]
        let timeout = state.measurement.as_ref().map_or(timeout, |measurement| {
            measurement.policy.timeout(state.mapped, timeout)
        });
        events.dispatch(timeout, &mut state)?;
        #[cfg(feature = "benchmark")]
        if let Some(measurement) = &state.measurement {
            measurement.dispatched();
        }
    }
    #[cfg(feature = "benchmark")]
    {
        let until = Instant::now() + std::time::Duration::from_secs(1);
        while state.measurement.as_ref().is_some_and(|m| m.pending()) && Instant::now() < until {
            events.dispatch(
                Some(until.saturating_duration_since(Instant::now())),
                &mut state,
            )?;
        }
    }
    state.rendering.take();
    Ok(())
}

struct Surface {
    registry: RegistryState,
    seats: SeatState,
    outputs: OutputState,
    compositor: CompositorState,
    shm: Shm,
    layer: LayerSurface,
    pointer: Option<ThemedPointer>,
    cursor: PublishedCursor,
    keyboard: Option<wl_keyboard::WlKeyboard>,
    modifiers: Modifiers,
    buffers: crate::presentation_buffers::Buffers,
    size: (u32, u32),
    scale: u32,
    configured: bool,
    mapped: bool,
    keyboard_interactive: bool,
    pointer_regions: Vec<Rect>,
    frame_pending: bool,
    preparation: crate::schedule::FramePreparation,
    awaiting_slot: bool,
    rendering: Option<crate::presentation_buffers::render::RenderJob>,
    products: retinue_frame::sections::SurfaceProducts,
    render_regions: Vec<Rect>,
    #[cfg(feature = "benchmark")]
    render_started: Option<Instant>,
    render_wake: crate::schedule::Ping,
    repaint: Mapped<SurfaceInk>,
    closed: bool,
    app: Box<dyn Application>,
    clipboard: clipboard::Clipboard,
    loop_handle: LoopHandle<'static, Self>,
    #[cfg(feature = "benchmark")]
    measurement: Option<benchmark::Measurement>,
}

impl Surface {
    fn sync_mapping(&mut self) {
        let visible = self.app.visible();
        if visible != self.mapped {
            self.mapped = visible;
            if cfg!(debug_assertions) {
                eprintln!("retinue-ui: mapped={}", self.mapped);
            }
            self.configured = false;
            self.frame_pending = false;
            if self.mapped {
                self.keyboard_interactive = self.app.keyboard_interactive();
                OverlayLayerState::full_output(self.keyboard_mode()).apply(&self.layer);
                self.layer.wl_surface().set_buffer_scale(self.scale as i32);
                self.layer.commit();
            } else {
                self.layer
                    .set_keyboard_interactivity(KeyboardInteractivity::None);
                self.layer.wl_surface().attach(None, 0, 0);
                self.layer.commit();
                self.buffers.clear();
                self.awaiting_slot = false;
                self.reset_products();
                self.repaint.reset();
            }
            self.repaint.invalidate(Damage::Full);
        }
    }

    fn reset_products(&mut self) {
        #[cfg(feature = "benchmark")]
        if self.measurement.as_ref().is_some_and(|m| m.verify_direct) {
            self.products =
                retinue_frame::sections::SurfaceProducts::new(0, std::num::NonZeroUsize::MIN);
            return;
        }
        self.products = Default::default();
    }
    fn drawable(&mut self) -> bool {
        self.mapped
            && self.configured
            && !self.frame_pending
            && !self.preparation.waiting()
            && self.rendering.is_none()
            && self.buffers.drawable()
    }

    fn keyboard_mode(&self) -> KeyboardInteractivity {
        if self.keyboard_interactive {
            KeyboardInteractivity::Exclusive
        } else {
            KeyboardInteractivity::None
        }
    }

    fn draw(&mut self) -> Result<(), Box<dyn std::error::Error>> {
        if self.rendering.is_some() {
            return Ok(());
        }
        let size = crate::presentation_buffers::buffer_size(self.size, self.scale)?;
        #[cfg(feature = "benchmark")]
        let paint_start = Instant::now();
        if poll_candidate(
            &mut self.preparation,
            &mut self.awaiting_slot,
            || self.buffers.drawable(),
            || self.app.poll_prepare(size, self.scale),
        )?
        .is_pending()
        {
            return Ok(());
        }
        let program = self.app.frame_program()?;
        #[cfg(feature = "benchmark")]
        let transfer = self
            .measurement
            .as_ref()
            .map(|m| m.transfer)
            .unwrap_or_default();
        #[cfg(feature = "benchmark")]
        if transfer == benchmark::Transfer::Full {
            self.repaint.invalidate(Damage::Full);
        }
        let ink = SurfaceInk(program, [0; 4]);
        let regions = || surface_regions(self.app.pointer_regions(), self.scale);
        let Some(bind) = self.repaint.resolve(size, ink, SurfaceInk::changes) else {
            if self.app.has_pending_effects() {
                let regions = regions();
                if let Some(region) =
                    pointer_region(&self.compositor, &self.pointer_regions, &regions)?
                {
                    self.layer
                        .wl_surface()
                        .set_input_region(Some(region.wl_region()));
                    self.layer.commit();
                    self.pointer_regions = regions;
                }
                self.app.presented();
            }
            return Ok(());
        };
        #[cfg(feature = "benchmark")]
        let latest = (transfer == benchmark::Transfer::ReleasedLatest)
            .then(|| self.buffers.latest_writable(size, wl_shm::Format::Argb8888))
            .flatten();
        #[cfg(not(feature = "benchmark"))]
        let latest = None;
        let slot = match latest {
            Some(slot) => Some(slot),
            None => self
                .buffers
                .acquire(&self.shm, size, wl_shm::Format::Argb8888, false)?,
        };
        let Some(slot) = slot else {
            self.awaiting_slot = true;
            return Ok(());
        };
        #[cfg(feature = "benchmark")]
        let source = !matches!(
            transfer,
            benchmark::Transfer::Full | benchmark::Transfer::Repair
        );
        #[cfg(not(feature = "benchmark"))]
        let source = true;
        let lease = self
            .buffers
            .detach_with_source(slot, source)
            .ok_or("overlay buffer lease unavailable")?;
        let plan = bind(slot);
        let host = self.app.render_host();
        self.render_regions = regions();
        let wake = self.render_wake.clone();
        #[cfg(feature = "benchmark")]
        if let Some(m) = &self.measurement {
            m.storage(self.buffers.allocated_bytes(), latest.is_some());
            m.prepared();
            self.render_started = Some(paint_start);
        }
        self.rendering = Some(MappedIssue::submit(
            &self.repaint,
            plan,
            lease,
            &host,
            self.app.render_threads(),
            &self.products,
            Arc::new(move || wake.ping()),
        )?);
        Ok(())
    }

    fn finish_render(&mut self, qh: &QueueHandle<Self>) -> Result<(), Box<dyn std::error::Error>> {
        let Some(result) = self.rendering.as_mut().and_then(|job| job.poll()) else {
            return Ok(());
        };
        self.rendering.take();
        let rendered = result?;
        let Some(index) = self.buffers.restore(rendered.lease) else {
            return Ok(());
        };
        if !self.mapped || !self.configured {
            return Ok(());
        }
        let regions = std::mem::take(&mut self.render_regions);
        let region = pointer_region(&self.compositor, &self.pointer_regions, &regions)?;
        #[cfg(feature = "benchmark")]
        self.prepare_commit_reference()?;
        let size = crate::presentation_buffers::buffer_size(self.size, self.scale)?;
        let surface = self.layer.wl_surface();
        match self.repaint.present(rendered.submission.frame, |change| {
            let damage = change.regions(size);
            self.buffers.present(index, surface, &damage, || {
                if let Some(region) = region.as_ref() {
                    surface.set_input_region(Some(region.wl_region()));
                }
                surface.frame(qh, surface.clone());
                #[cfg(feature = "benchmark")]
                if let Some(m) = &mut self.measurement {
                    m.submit(
                        surface,
                        qh,
                        self.render_started.take().unwrap(),
                        rendered.finished,
                    );
                }
            })?;
            #[cfg(feature = "benchmark")]
            if let Some(m) = &self.measurement {
                m.work(&rendered.submission.work, damage.area());
            }
            Ok::<_, String>(())
        }) {
            Ok(()) => {
                self.pointer_regions = regions;
                self.frame_pending = true;
                self.app.presented();
            }
            Err(Rejection::Obsolete) => (),
            Err(Rejection::Host(e)) => return Err(e.into()),
        }
        Ok(())
    }
}

fn pointer_region(
    compositor: &CompositorState,
    displayed: &[Rect],
    next: &[Rect],
) -> Result<Option<Region>, Box<dyn std::error::Error>> {
    if next == displayed {
        return Ok(None);
    }
    let region = Region::new(compositor)?;
    for r in next {
        region.add(r.x as i32, r.y as i32, r.width as i32, r.height as i32);
    }
    Ok(Some(region))
}

impl CompositorHandler for Surface {
    fn scale_factor_changed(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        surface: &wl_surface::WlSurface,
        scale: i32,
    ) {
        if self
            .pointer
            .as_ref()
            .is_some_and(|p| p.surface() == surface)
        {
            self.cursor.invalidate();
        }
        if surface != self.layer.wl_surface() || self.scale == scale.max(1) as u32 {
            return;
        }
        self.scale = scale.max(1) as u32;
        self.layer.wl_surface().set_buffer_scale(self.scale as i32);
        self.buffers.clear();
        self.awaiting_slot = false;
        self.repaint.reset();
    }
    fn transform_changed(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_surface::WlSurface,
        _: wl_output::Transform,
    ) {
    }
    fn frame(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: u32) {
        self.frame_pending = false;
    }
    fn surface_enter(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_surface::WlSurface,
        _: &wl_output::WlOutput,
    ) {
    }
    fn surface_leave(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_surface::WlSurface,
        _: &wl_output::WlOutput,
    ) {
    }
}
impl LayerShellHandler for Surface {
    fn closed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &LayerSurface) {
        self.closed = true;
    }
    fn configure(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &LayerSurface,
        configure: LayerSurfaceConfigure,
        _: u32,
    ) {
        if cfg!(debug_assertions) {
            eprintln!("retinue-ui: configured={:?}", configure.new_size);
        }
        if self.size != configure.new_size {
            self.size = configure.new_size;
            self.buffers.clear();
            self.awaiting_slot = false;
            self.repaint.reset();
        }
        self.configured = true;
        self.repaint.invalidate(Damage::Full);
    }
}
impl OutputHandler for Surface {
    fn output_state(&mut self) -> &mut OutputState {
        &mut self.outputs
    }
    fn new_output(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
    fn update_output(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
    fn output_destroyed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
}
impl SeatHandler for Surface {
    fn seat_state(&mut self) -> &mut SeatState {
        &mut self.seats
    }
    fn new_seat(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_seat::WlSeat) {}
    fn new_capability(
        &mut self,
        _: &Connection,
        qh: &QueueHandle<Self>,
        seat: wl_seat::WlSeat,
        capability: Capability,
    ) {
        if capability == Capability::Keyboard && self.keyboard.is_none() {
            let connection = qh.clone();
            self.keyboard = self
                .seats
                .get_keyboard_with_repeat(
                    qh,
                    &seat,
                    None,
                    self.loop_handle.clone(),
                    Box::new(move |state, keyboard, event| {
                        state.key(&connection, keyboard, None, event);
                    }),
                )
                .ok();
            self.clipboard.attach(qh, &seat);
        }
        if capability == Capability::Pointer && self.pointer.is_none() {
            self.pointer = self
                .seats
                .get_pointer_with_theme(
                    qh,
                    &seat,
                    self.shm.wl_shm(),
                    self.compositor.create_surface(qh),
                    ThemeSpec::default(),
                )
                .ok();
        }
    }
    fn remove_capability(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: wl_seat::WlSeat,
        capability: Capability,
    ) {
        if capability == Capability::Keyboard {
            self.cancel_paste();
            self.clipboard.detach();
            if let Some(k) = self.keyboard.take() {
                k.release();
            }
        }
        if capability == Capability::Pointer {
            self.cursor.invalidate();
            if let Some(p) = self.pointer.take() {
                p.pointer().release();
            }
        }
    }
    fn remove_seat(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_seat::WlSeat) {}
}
impl PointerHandler for Surface {
    fn pointer_frame(
        &mut self,
        connection: &Connection,
        qh: &QueueHandle<Self>,
        _: &wl_pointer::WlPointer,
        events: &[PointerEvent],
    ) {
        #[cfg(feature = "benchmark")]
        if let Some(measurement) = &self.measurement {
            measurement.pointer_frame(events, self.layer.wl_surface(), self.rendering.is_some());
        }
        for event in events {
            if &event.surface != self.layer.wl_surface() {
                continue;
            }
            let (x, y) = event.position;
            if matches!(event.kind, PointerEventKind::Enter { .. }) {
                self.cursor.invalidate();
            }
            let input = match event.kind {
                PointerEventKind::Enter { .. } | PointerEventKind::Motion { .. } => {
                    Input::Motion(x, y)
                }
                PointerEventKind::Press { button: 0x110, .. } => Input::Press {
                    x,
                    y,
                    shift: self.modifiers.shift,
                },
                PointerEventKind::Leave { .. } => Input::PointerLeave,
                PointerEventKind::Release { button: 0x110, .. } => Input::Release,
                PointerEventKind::Axis { vertical, .. } => {
                    let amount = wheel_steps(vertical);
                    if amount == 0. {
                        continue;
                    }
                    Input::Scroll {
                        x,
                        y,
                        amount,
                        shift: self.modifiers.shift,
                        alt: self.modifiers.alt,
                    }
                }
                _ => continue,
            };
            if matches!(input, Input::Press { .. } | Input::PointerLeave) {
                self.cancel_paste();
            }
            self.preparation.request(self.app.input(input));
            if let PointerEventKind::Press {
                button: 0x110,
                serial,
                ..
            } = event.kind
                && let Some(text) = self.app.take_pointer_copy()
                && !self.clipboard.copy(qh, serial, text)
            {
                self.preparation.request(self.app.input(Input::CopyFailed));
            }
            if !matches!(event.kind, PointerEventKind::Leave { .. })
                && let Some(p) = &self.pointer
            {
                self.cursor.publish(
                    if self.app.text_cursor() {
                        CursorIcon::Text
                    } else {
                        CursorIcon::Default
                    },
                    |icon| p.set_cursor(connection, icon),
                );
            }
        }
    }
}
impl KeyboardHandler for Surface {
    fn enter(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_keyboard::WlKeyboard,
        _: &wl_surface::WlSurface,
        _: u32,
        _: &[u32],
        _: &[smithay_client_toolkit::seat::keyboard::Keysym],
    ) {
    }
    fn leave(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_keyboard::WlKeyboard,
        _: &wl_surface::WlSurface,
        _: u32,
    ) {
        if self.mapped {
            self.cancel_paste();
            self.preparation.request(self.app.input(Input::FocusLost));
        }
    }
    fn press_key(
        &mut self,
        _: &Connection,
        qh: &QueueHandle<Self>,
        keyboard: &wl_keyboard::WlKeyboard,
        serial: u32,
        event: KeyEvent,
    ) {
        self.key(qh, keyboard, Some(serial), event);
    }
    fn repeat_key(
        &mut self,
        _: &Connection,
        qh: &QueueHandle<Self>,
        keyboard: &wl_keyboard::WlKeyboard,
        _: u32,
        event: KeyEvent,
    ) {
        self.key(qh, keyboard, None, event);
    }
    fn release_key(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_keyboard::WlKeyboard,
        _: u32,
        _: KeyEvent,
    ) {
    }
    fn update_modifiers(
        &mut self,
        _: &Connection,
        _: &QueueHandle<Self>,
        _: &wl_keyboard::WlKeyboard,
        _: u32,
        modifiers: Modifiers,
        _: RawModifiers,
        _: u32,
    ) {
        self.modifiers = modifiers;
    }
}
impl ShmHandler for Surface {
    fn shm_state(&mut self) -> &mut Shm {
        &mut self.shm
    }
}
impl ProvidesRegistryState for Surface {
    fn registry(&mut self) -> &mut RegistryState {
        &mut self.registry
    }
    registry_handlers![OutputState, SeatState];
}
delegate_compositor!(Surface);
delegate_layer!(Surface);
delegate_output!(Surface);
delegate_seat!(Surface);
delegate_pointer!(Surface);
delegate_keyboard!(Surface);
delegate_shm!(Surface);
delegate_registry!(Surface);
