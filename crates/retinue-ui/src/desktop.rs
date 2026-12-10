pub use crate::schedule::SceneRequest;
pub use accesskit;
pub use winit;
pub mod clipboard;

mod frame_clock;
mod issue;
use crate::presentation_buffers::mapped::{MappedIssue, SurfaceInk};
mod presentation;
use frame_clock::FrameClock;
#[cfg(feature = "profiling")]
pub use presentation::Wayland as MappedWindow;

use accesskit::{ActionRequest, TreeUpdate};
use accesskit_winit::{Adapter, WindowEvent as AccessEvent};
use presentation::Surface;
use retinue_render::{
    damage::Damage,
    painter::{Painter, render_thread_budget},
};
use std::{num::NonZeroU32, path::PathBuf, sync::Arc, task::Poll, time::Instant};
use winit::{
    application::ApplicationHandler,
    event::WindowEvent,
    event_loop::{ActiveEventLoop, ControlFlow, EventLoop, EventLoopProxy},
    raw_window_handle::{HasDisplayHandle, RawDisplayHandle},
    window::{Window, WindowAttributes, WindowId},
};

pub trait Application {
    type Message: Send + 'static;
    fn attributes(&self) -> WindowAttributes;
    fn resize(&mut self, size: (u32, u32), display_scale: f64);
    fn event(&mut self, event: &WindowEvent, window: &Window) -> SceneRequest;
    fn sync_input_method(&mut self, _window: &Window) -> SceneRequest {
        SceneRequest::Idle
    }
    fn message(&mut self, message: Self::Message) -> SceneRequest;
    fn set_waker(&mut self, _wake: retinue_render::Wake) {}
    fn poll_prepare(&mut self) -> Result<Poll<()>, String> {
        Ok(Poll::Ready(()))
    }
    fn frame_program(
        &self,
        programs: &mut crate::lowering::programs::Programs,
    ) -> crate::lowering::programs::Output;
    fn surface_products(&self) -> &retinue_frame::sections::SurfaceProducts;
    fn end_presentation(&mut self) {}
    /// Publish the input geometry when its pixels are accepted or already displayed.
    fn presentation_receipt(&self) -> Option<Box<dyn FnOnce()>> {
        None
    }
    fn background(&self) -> [u8; 4];
    fn accessibility(&self) -> TreeUpdate;
    fn access(&mut self, request: ActionRequest, window: &Window) -> SceneRequest;
    fn tick(&mut self, _now: Instant) -> SceneRequest {
        SceneRequest::Idle
    }
    fn deadline(&self) -> Option<Instant> {
        None
    }
    /// One-shot nonvisual deadline; `maintain` must advance or clear it.
    fn maintenance_deadline(&self) -> Option<Instant> {
        None
    }
    /// Nonvisual work that must also run while the window is occluded.
    fn maintain(&mut self, _now: Instant) {}
    fn render_host(&self) -> retinue_render::RenderHost;
    fn ready(&self) -> bool {
        true
    }
    fn close_requested(&self) -> bool {
        false
    }
}

pub enum Event<M> {
    Message(M),
    Accessibility(accesskit_winit::Event),
    RenderComplete,
    PrepareComplete,
}

impl<M> From<accesskit_winit::Event> for Event<M> {
    fn from(event: accesskit_winit::Event) -> Self {
        Self::Accessibility(event)
    }
}

pub struct Sender<M: Send + 'static>(EventLoopProxy<Event<M>>);

impl<M: Send + 'static> Clone for Sender<M> {
    fn clone(&self) -> Self {
        Self(self.0.clone())
    }
}

impl<M: Send + 'static> Sender<M> {
    pub fn send(&self, message: M) -> bool {
        self.0.send_event(Event::Message(message)).is_ok()
    }
}

#[derive(Default)]
pub struct Options {
    pub capture: Option<PathBuf>,
    pub exit_after_capture: bool,
}

pub fn render_threads() -> NonZeroU32 {
    render_thread_budget(6)
}

pub fn run<A: Application>(
    create: impl FnOnce(Sender<A::Message>) -> Result<A, String>,
    options: Options,
) -> Result<(), String> {
    let events = EventLoop::<Event<A::Message>>::with_user_event()
        .build()
        .map_err(|e| e.to_string())?;
    let proxy = events.create_proxy();
    let mut app = create(Sender(proxy.clone()))?;
    let wake = proxy.clone();
    app.set_waker(Arc::new(move || {
        let _ = wake.send_event(Event::PrepareComplete);
    }));
    let mut host = Host {
        app,
        proxy,
        native: None,
        damage: issue::Output::new(false),
        options,
        failure: None,
        occluded: false,
        threads: render_threads(),
        frames: FrameClock::default(),
        rendering: None,
        preparation: Default::default(),
        programs: Default::default(),
    };
    events.run_app(&mut host).map_err(|e| e.to_string())?;
    host.failure.take().map_or(Ok(()), Err)
}

struct NativeWindow {
    adapter: Adapter,
    surface: Surface,
    window: Arc<Window>,
    size: winit::dpi::PhysicalSize<u32>,
}

struct Host<A: Application> {
    programs: crate::lowering::programs::Programs,
    app: A,
    proxy: EventLoopProxy<Event<A::Message>>,
    native: Option<NativeWindow>,
    damage: issue::Output,
    preparation: crate::schedule::FramePreparation,
    options: Options,
    failure: Option<String>,
    occluded: bool,
    threads: NonZeroU32,
    frames: FrameClock,
    rendering: Option<PendingWindow>,
}

struct PendingWindow {
    job: crate::presentation_buffers::render::RenderJob,
    capture: Option<PathBuf>,
    receipt: Option<Box<dyn FnOnce()>>,
}

impl<A: Application> Drop for Host<A> {
    fn drop(&mut self) {
        self.rendering.take();
    }
}

impl<A: Application> Host<A> {
    fn fail(&mut self, events: &ActiveEventLoop, error: impl ToString) {
        self.failure = Some(error.to_string());
        events.exit();
    }

    fn request(&mut self, request: SceneRequest) {
        if request == SceneRequest::Resolve {
            if let Some(native) = &mut self.native {
                native.adapter.update_if_active(|| self.app.accessibility());
            }
        }
        self.preparation.request(request);
    }

    fn resize(&mut self) -> Result<(), String> {
        let Some(native) = &mut self.native else {
            return Ok(());
        };
        let size = native.window.inner_size();
        if let (Some(width), Some(height)) =
            (NonZeroU32::new(size.width), NonZeroU32::new(size.height))
        {
            native
                .surface
                .resize(width, height)
                .map_err(|e| e.to_string())?;
        }
        native.size = size;
        self.app
            .resize((size.width, size.height), native.window.scale_factor());
        native.adapter.update_if_active(|| self.app.accessibility());
        self.damage.reset();
        Ok(())
    }

    fn draw(&mut self, events: &ActiveEventLoop) -> Result<(), String> {
        if self.rendering.is_some() || self.preparation.waiting() {
            return Ok(());
        }
        let Some(native) = &mut self.native else {
            return Ok(());
        };
        // A requested window resize can precede its event and the matching buffer resize.
        let size = native.size;
        if size.width == 0
            || size.height == 0
            || (!self.damage.is_dirty() && !self.preparation.ready())
        {
            return Ok(());
        }
        self.preparation.start();
        if self.app.poll_prepare()?.is_pending() {
            self.preparation.pending();
            return Ok(());
        }
        let host = self.app.render_host();
        let program = self.programs.root(|db| self.app.frame_program(db))?;
        let bg = self.app.background();
        let scene = SurfaceInk(program.clone(), bg);
        let capture = self
            .options
            .capture
            .as_ref()
            .filter(|_| self.app.ready())
            .cloned();
        if let issue::Output::Mapped(owner) = &mut self.damage {
            self.preparation.finish();
            let size = (size.width, size.height);
            let Some(bind) = owner.resolve(size, scene, SurfaceInk::changes) else {
                if let Some(accept) = self.app.presentation_receipt() {
                    accept();
                    native.adapter.update_if_active(|| self.app.accessibility());
                }
                return Ok(());
            };
            let Some(lease) = native.surface.lease()? else {
                self.preparation.request(SceneRequest::Resolve);
                return Ok(());
            };
            let plan = bind(lease.index());
            let proxy = self.proxy.clone();
            let wake: retinue_render::Wake = Arc::new(move || {
                let _ = proxy.send_event(Event::RenderComplete);
            });
            let job = MappedIssue::submit(
                owner,
                plan,
                lease,
                &host,
                self.threads,
                self.app.surface_products(),
                wake,
            )?;
            self.rendering = Some(PendingWindow {
                job,
                capture,
                receipt: self.app.presentation_receipt(),
            });
            return Ok(());
        }
        let issue::Output::ByAge(owner) = &mut self.damage else {
            unreachable!()
        };
        self.preparation.finish();
        let size = (size.width, size.height);
        let Some(bind) = owner.resolve(size, scene, SurfaceInk::changes) else {
            if let Some(accept) = self.app.presentation_receipt() {
                accept();
                native.adapter.update_if_active(|| self.app.accessibility());
            }
            return Ok(());
        };
        let mut buffer = native.surface.borrowed()?;
        let plan = bind(buffer.age());
        let receipt = self.app.presentation_receipt();
        let drawn = plan
            .issue(|scene, repair, _| -> Result<(), String> {
                let ink = scene.0.borrowed_target(
                    size,
                    repair,
                    self.app.surface_products(),
                    &host.executor(),
                    std::num::NonZeroUsize::new(host.task_threads(self.threads).get() as usize)
                        .unwrap(),
                )?;
                if let Some(ink) = ink {
                    let pool = host.executor();
                    let pause = pool.pause_background();
                    let width = pause.available_width(
                        std::num::NonZeroUsize::new(host.task_threads(self.threads).get() as usize)
                            .unwrap(),
                    );
                    let mut p = Painter::with_threads(
                        buffer.pixels(),
                        size.0,
                        size.1,
                        NonZeroU32::new(width.get() as u32).unwrap(),
                    )
                    .map_err(|e| e.to_string())?;
                    ink.paint_on(&mut p, scene.1);
                    p.finish().map_err(|e| e.to_string())?;
                }
                Ok(())
            })
            .map_err(|(_, e)| format!("desktop issue: {e:?}"))?;
        owner
            .present(drawn, |damage| {
                if let Some(path) = &capture {
                    let pixels = buffer.pixels();
                    image::RgbImage::from_fn(size.0, size.1, |x, y| {
                        let n = ((y * size.0 + x) * 4) as usize;
                        image::Rgb([pixels[n + 2], pixels[n + 1], pixels[n]])
                    })
                    .save(path)
                    .map_err(|e| e.to_string())?;
                }
                native.window.pre_present_notify();
                buffer.present(&damage.regions(size))
            })
            .map_err(|e| format!("desktop presentation: {e:?}"))?;
        if let Some(accepted) = receipt {
            accepted();
            native.adapter.update_if_active(|| self.app.accessibility());
        }
        if capture.is_some() {
            self.options.capture = None;
            if self.options.exit_after_capture {
                events.exit();
            }
        }
        Ok(())
    }

    fn finish_render(&mut self, events: &ActiveEventLoop) -> Result<(), String> {
        let Some(result) = self
            .rendering
            .as_mut()
            .and_then(|pending| pending.job.poll())
        else {
            return Ok(());
        };
        let pending = self.rendering.take().unwrap();
        self.present(result?, pending.capture, pending.receipt, events)
    }

    fn present(
        &mut self,
        mut rendered: crate::presentation_buffers::render::Rendered,
        capture: Option<PathBuf>,
        receipt: Option<Box<dyn FnOnce()>>,
        events: &ActiveEventLoop,
    ) -> Result<(), String> {
        let Some(native) = &mut self.native else {
            return Ok(());
        };
        let issue::Output::Mapped(owner) = &mut self.damage else {
            return Ok(());
        };
        let size = native.size;
        let result = owner.present(rendered.submission.frame, |damage| {
            if let Some(path) = &capture {
                let pixels = rendered
                    .lease
                    .pixels()
                    .ok_or("capture mapping unavailable")?
                    .target;
                image::RgbImage::from_fn(size.width, size.height, |x, y| {
                    let n = ((y * size.width + x) * 4) as usize;
                    image::Rgb([pixels[n + 2], pixels[n + 1], pixels[n]])
                })
                .save(path)
                .map_err(|error| error.to_string())?;
            }
            native
                .surface
                .present(rendered.lease, &damage.regions((size.width, size.height)))?
                .then_some(())
                .ok_or_else(|| "window allocation retired before commit".to_owned())
        });
        match result {
            Err(retinue_frame::surface::Rejection::Obsolete) => return Ok(()),
            Err(retinue_frame::surface::Rejection::Host(error)) => return Err(error),
            Ok(()) => {
                if let Some(accepted) = receipt {
                    accepted();
                    native.adapter.update_if_active(|| self.app.accessibility());
                }
                if capture.is_some() {
                    self.options.capture = None;
                    if self.options.exit_after_capture {
                        events.exit();
                    }
                }
            }
        }
        Ok(())
    }
}

impl<A: Application> ApplicationHandler<Event<A::Message>> for Host<A> {
    fn resumed(&mut self, events: &ActiveEventLoop) {
        if self.native.is_some() {
            return;
        }
        let result = (|| {
            let window = Arc::new(
                events
                    .create_window(self.app.attributes().with_visible(false))
                    .map_err(|e| e.to_string())?,
            );
            let adapter = Adapter::with_event_loop_proxy(events, &window, self.proxy.clone());
            match window.display_handle().map_err(|e| e.to_string())?.as_raw() {
                RawDisplayHandle::Wayland(_)
                | RawDisplayHandle::Xlib(_)
                | RawDisplayHandle::Xcb(_) => {}
                _ => return Err("desktop presentation requires Wayland or X11".into()),
            }
            let surface = Surface::new(window.clone())?;
            self.damage = issue::Output::new(surface.leases());
            crate::drawing::text::prepare_host_fonts(&self.app.render_host());
            self.native = Some(NativeWindow {
                adapter,
                surface,
                window: window.clone(),
                size: winit::dpi::PhysicalSize::new(0, 0),
            });
            self.resize()?;
            window.set_visible(true);
            window.request_redraw();
            Ok::<(), String>(())
        })();
        if let Err(error) = result {
            self.fail(events, error);
        }
    }

    fn suspended(&mut self, _events: &ActiveEventLoop) {
        self.rendering.take();
        self.app.end_presentation();
        self.native = None;
        self.damage.reset();
    }

    fn user_event(&mut self, events: &ActiveEventLoop, event: Event<A::Message>) {
        let request = match event {
            Event::RenderComplete => {
                if let Err(error) = self.finish_render(events) {
                    self.fail(events, error);
                }
                SceneRequest::Idle
            }
            Event::PrepareComplete => {
                self.preparation.wake();
                SceneRequest::Idle
            }
            Event::Message(message) => self.app.message(message),
            Event::Accessibility(event) => {
                let Some(native) = &mut self.native else {
                    return;
                };
                if event.window_id != native.window.id() {
                    return;
                }
                match event.window_event {
                    AccessEvent::InitialTreeRequested => {
                        native.adapter.update_if_active(|| self.app.accessibility());
                        SceneRequest::Idle
                    }
                    AccessEvent::ActionRequested(request) => {
                        self.app.access(request, &native.window)
                    }
                    AccessEvent::AccessibilityDeactivated => SceneRequest::Idle,
                }
            }
        };
        self.request(request);
    }

    fn window_event(&mut self, events: &ActiveEventLoop, id: WindowId, event: WindowEvent) {
        let Some(native) = &mut self.native else {
            return;
        };
        if native.window.id() != id {
            return;
        }
        native.adapter.process_event(&native.window, &event);
        match &event {
            WindowEvent::CloseRequested => events.exit(),
            WindowEvent::Resized(_) | WindowEvent::ScaleFactorChanged { .. } => {
                if let Err(error) = self.resize() {
                    self.fail(events, error);
                } else if let Some(native) = &self.native {
                    let request = self.app.event(&event, &native.window);
                    self.request(request);
                }
            }
            WindowEvent::RedrawRequested => {
                self.frames.frame_started();
                if self.preparation.can_sample() && self.rendering.is_none() {
                    let request = self.app.tick(Instant::now());
                    self.request(request);
                }
                self.frames.schedule(self.app.deadline());
                if let Err(error) = self.draw(events) {
                    self.fail(events, error);
                }
            }
            WindowEvent::Occluded(occluded) => {
                self.occluded = *occluded;
                if !occluded {
                    self.damage.reset();
                    self.frames.frame_started();
                }
            }
            _ => {
                let request = self.app.event(&event, &native.window);
                self.request(request);
            }
        }
    }

    fn about_to_wait(&mut self, events: &ActiveEventLoop) {
        if let Some(native) = &self.native {
            let request = self.app.sync_input_method(&native.window);
            self.request(request);
        }
        if self.app.close_requested() {
            events.exit();
            return;
        }
        let now = Instant::now();
        if self
            .app
            .maintenance_deadline()
            .is_some_and(|due| due <= now)
        {
            self.app.maintain(now);
        }
        let maintenance = self.app.maintenance_deadline();
        if self.occluded
            || self.rendering.is_some()
            || self.preparation.waiting()
            || self
                .native
                .as_ref()
                .is_some_and(|native| native.surface.waiting())
        {
            events.set_control_flow(
                self.frames
                    .wake_deadline(maintenance, false)
                    .map_or(ControlFlow::Wait, ControlFlow::WaitUntil),
            );
            return;
        }
        if self.options.capture.is_some() && self.app.ready() {
            self.damage.invalidate(Damage::Full);
        }
        if self.frames.request(
            self.damage.is_dirty() || self.preparation.ready(),
            self.app.deadline(),
            now,
        ) {
            if let Some(native) = &self.native {
                native.window.request_redraw();
            }
        }
        events.set_control_flow(
            self.frames
                .wake_deadline(maintenance, true)
                .map_or(ControlFlow::Wait, ControlFlow::WaitUntil),
        );
    }
}
