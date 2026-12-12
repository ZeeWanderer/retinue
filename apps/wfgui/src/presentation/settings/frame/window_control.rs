//! Real compositor control. Only the untimed oracle and protocol roundtrip
//! are synchronous; the owner receives a wake when native workers finish.
use super::input::{Event, Input};
use super::*;
mod pointer {
    include!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/tests/support/pointer.rs"
    ));
}
use retinue_frame::surface::{
    Drawn, Rejection, Target,
    repair::{RepairSurface, Revision},
};
use retinue_render::work::{Executor, Graph, Limits, OwnedOutput, Priority, Submission};
use retinue_ui::{
    desktop::{
        MappedWindow,
        winit::{
            application::ApplicationHandler,
            dpi::PhysicalSize,
            event::{ButtonSource, ElementState, MouseButton, WindowEvent},
            event_loop::{ActiveEventLoop, EventLoop, EventLoopProxy},
            platform::wayland::EventLoopBuilderExtWayland,
            window::{Window as NativeWindow, WindowAttributes, WindowId},
        },
    },
    presentation_buffers::Lease,
};
use std::{
    collections::HashMap,
    num::{NonZeroU32, NonZeroUsize},
};

type Completion = (Drawn<Revision<Epoch>, usize>, Lease, u64);
struct Trial {
    pool: Executor,
    products: retinue_render::ink::text::SamplePreparation,
    width: NonZeroUsize,
    proxy: EventLoopProxy,
    window: Option<(Arc<dyn NativeWindow>, MappedWindow)>,
    program: SettingsProgram,
    surface: RepairSurface<Epoch>,
    targets: HashMap<usize, Target<usize>>,
    target_size: Option<Size>,
    pending: Option<(Submission, OwnedOutput<Completion>)>,
    pointer: pointer::Pointer,
    input: Input,
    ready: bool,
    button_events: usize,
    step: usize,
    commits: usize,
    copied: u64,
}
impl ApplicationHandler for Trial {
    fn can_create_surfaces(&mut self, events: &dyn ActiveEventLoop) {
        if self.window.is_some() {
            return;
        }
        let window: Arc<dyn NativeWindow> = Arc::from(
            events
                .create_window(
                    WindowAttributes::default()
                        .with_title("Retinue frame control")
                        .with_decorations(false)
                        .with_surface_size(PhysicalSize::new(1000, 760)),
                )
                .unwrap(),
        );
        let surface = MappedWindow::new(window.clone()).unwrap();
        window.request_redraw();
        self.window = Some((window, surface));
    }
    fn window_event(&mut self, _: &dyn ActiveEventLoop, _: WindowId, event: WindowEvent) {
        let now = std::time::Instant::now();
        match event {
            WindowEvent::PointerEntered { position, .. }
            | WindowEvent::PointerMoved { position, .. } => {
                let (x, y) = (position.x as u32, position.y as u32);
                let accepted = self.surface.accepted();
                self.input.event(accepted, Event::Move(x, y), now);
                if self.step == 1 && accepted.and_then(|p| p.hit(x, y)) == Some(Action::ClearSource)
                {
                    self.ready = true;
                    self.window.as_ref().unwrap().0.request_redraw();
                }
                return;
            }
            WindowEvent::PointerButton {
                button: ButtonSource::Mouse(MouseButton::Left),
                position,
                state,
                ..
            } if matches!(self.step, 2 | 3) => {
                let (x, y) = (position.x as u32, position.y as u32);
                let e = match state {
                    ElementState::Pressed => Event::Down(x, y),
                    ElementState::Released => Event::Up(x, y),
                };
                let effect = self.input.event(self.surface.accepted(), e, now);
                assert!(matches!(effect, super::super::Effect::None));
                self.button_events += 1;
                if state == ElementState::Released {
                    self.ready = true;
                    self.window.as_ref().unwrap().0.request_redraw();
                }
                return;
            }
            WindowEvent::RedrawRequested if self.ready && self.pending.is_none() => (),
            _ => return,
        }
        if self.window.is_none() {
            return;
        }
        let (window, mapped) = self.window.as_mut().unwrap();
        let size: Size = window.surface_size().into();
        let (Some(w), Some(h)) = (NonZeroU32::new(size.0), NonZeroU32::new(size.1)) else {
            return;
        };
        if self.target_size != Some(size) {
            mapped.resize(w, h);
            self.targets.clear();
            self.target_size = Some(size);
        }
        let Some(mut lease) = mapped.lease(true).unwrap() else {
            return;
        }; // release wakes the window
        let slot = lease.index();
        let readable = lease
            .source_index()
            .and_then(|i| self.targets.get(&i)?.known());
        let target = self
            .targets
            .remove(&slot)
            .unwrap_or_else(|| self.surface.target(slot));
        self.program.set_size(size);
        self.input.publish(&mut self.program, now);
        self.ready = false;
        let frame = self
            .surface
            .frame(self.program.resolve().0.clone(), size, Epoch::changes);
        let plan = self.surface.plan(target, frame);
        let mut graph = Graph::default();
        let pause = self.pool.pause_background();
        let output =
            graph.add_parallel_owned(&[], pause.available_width(self.width), move |_, workers| {
                let mut copied = 0;
                let pixels = lease.pixels().expect("exclusively acquired mapping");
                let source = readable.zip(pixels.source.map(|(_, bytes)| bytes));
                let drawn = plan
                    .issue_output(source, None, |epoch, output, id| {
                        assert_eq!(*id, slot);
                        copied = output.copied();
                        output.execute(pixels.target, |target, region| {
                            let mut paint = Painter::hosted(target, size.0, size.1, workers)?;
                            paint.repair(region);
                            paint.clear();
                            epoch.paint(&mut paint)?;
                            paint.finish()
                        })
                    })
                    .map_err(|(_, e): (_, Rejection<PainterError>)| {
                        retinue_render::work::Failure::Failed(format!("{e:?}").into())
                    })?;
                Ok((drawn, lease, copied))
            });
        let wake = self.proxy.clone();
        let job = self
            .pool
            .submit(graph, Priority::Foreground, move || {
                wake.wake_up();
            })
            .unwrap();
        self.pending = Some((job, output));
    }
    fn proxy_wake_up(&mut self, events: &dyn ActiveEventLoop) {
        let Some((job, mut output)) = self.pending.take() else {
            return;
        };
        match job.try_complete() {
            Ok(_) => (),
            Err(std::sync::mpsc::TryRecvError::Empty) => {
                self.pending = Some((job, output));
                return;
            }
            Err(error) => panic!("render job disconnected: {error}"),
        }
        let (drawn, mut lease, copied) = output.take().unwrap().unwrap();
        let (window, mapped) = self.window.as_mut().unwrap();
        let slot = lease.index();
        let size = self.program.resolve().0.window.size;
        let (w, h) = (
            NonZeroU32::new(size.0).unwrap(),
            NonZeroU32::new(size.1).unwrap(),
        );
        let old = self.surface.accepted_stamp();
        let previous_buttons = (self.step == 3).then(|| self.surface.accepted().unwrap().buttons());
        if self.step == 3 {
            // Replace the native pool after issue, while this lease is detached.
            mapped.resize(NonZeroU32::new(w.get() + 1).unwrap(), h);
            mapped.resize(w, h);
        }
        let (target, outcome) = self.surface.submit(drawn, |id, epoch, damage| {
            assert_eq!(*id, slot);
            let mut fresh = vec![0; size.0 as usize * size.1 as usize * 4];
            let mut p = Painter::new(&mut fresh, size.0, size.1).unwrap();
            epoch.paint(&mut p).unwrap();
            p.finish().unwrap();
            retinue_frame::control::check_native_repair(
                lease.pixels().unwrap().target,
                &fresh,
                "mapped Settings",
            );
            if !mapped.commit(lease, &damage.regions(size)).unwrap() {
                return Err("stale mapping");
            }
            Ok(())
        });
        if self.step == 3 {
            assert_eq!(outcome, Err(Rejection::Host("stale mapping")));
            assert_eq!(old, self.surface.accepted_stamp());
            assert_eq!(
                Some(self.surface.accepted().unwrap().buttons()),
                previous_buttons
            );
            assert_eq!(
                self.surface.accepted().unwrap().modal,
                Some(Action::ClearSource)
            );
            self.targets.clear();
        } else {
            outcome.unwrap();
            self.input
                .accepted(self.surface.accepted().unwrap(), std::time::Instant::now());
            self.targets.insert(slot, target);
            // Server processed attach/damage/commit. This is not a scanout receipt.
            mapped.sync_server().unwrap();
            self.commits += 1;
            self.copied += copied;
            self.products.after_accept(&self.pool, NonZeroUsize::MIN);
        }
        self.step += 1;
        let scene = self.surface.accepted().unwrap();
        match self.step {
            1 | 3 => {
                let action = if self.step == 1 {
                    Action::ClearSource
                } else {
                    Action::Cancel
                };
                let (_, r, _) = scene
                    .buttons()
                    .into_iter()
                    .find(|(a, r, enabled)| *a == action && *enabled && !r.is_empty())
                    .expect("visible control");
                let (x, y) = (r.x + r.width / 2, r.y + r.height / 2);
                assert_eq!(scene.hit(x, y), Some(action));
                self.pointer.position(x, y, size);
                if self.step == 3 {
                    assert_eq!(scene.modal, Some(Action::ClearSource));
                    self.pointer.click();
                }
            }
            2 => self.pointer.click(),
            4 => {
                self.ready = true;
                window.request_redraw();
            }
            5 => {
                assert_eq!(scene.modal, None);
                assert_eq!(self.input.focus, Some(Action::ClearSource));
                events.exit();
            }
            _ => unreachable!(),
        }
    }
}

#[test]
#[ignore = "run in a dedicated Wayland compositor via make test-frame-lab-window"]
fn frame_lab_settings_mapped_window() {
    let mut builder = EventLoop::builder();
    builder.with_wayland().with_any_thread(true);
    let mut events = builder.build().unwrap();
    let width = NonZeroUsize::new(4).unwrap();
    let faces = FontScope::default();
    let (fonts, products) = FontBindings::with_deferred_samples(1024 * 1024, 32);
    *faces.0.fonts.borrow_mut() = fonts;
    let mut trial = Trial {
        products,
        pool: Executor::new(Limits {
            participants: width,
            tasks: 4,
        }),
        width,
        proxy: events.create_proxy(),
        window: None,
        program: SettingsProgram::new(
            faces,
            (1000, 760),
            1.,
            Data {
                storage: Snapshot::fixture(),
                ..Default::default()
            },
            0,
            None,
            Interaction::default(),
        ),
        surface: RepairSurface::new(8),
        targets: HashMap::new(),
        target_size: None,
        pending: None,
        pointer: pointer::Pointer::headless(),
        input: Input::default(),
        ready: true,
        button_events: 0,
        step: 0,
        commits: 0,
        copied: 0,
    };
    events
        .run_on_demand_ext()
        .unwrap()
        .run_app_on_demand(&mut trial)
        .unwrap();
    assert_eq!((trial.step, trial.commits), (5, 4));
    assert_eq!(trial.button_events, 4);
    assert!(trial.copied > 0, "no accepted source mapping was exercised");
}
