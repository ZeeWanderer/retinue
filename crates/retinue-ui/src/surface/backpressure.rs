use super::*;
use std::{cell::Cell, rc::Rc, task::Poll, time::Duration};

#[derive(Default)]
struct Counts {
    visible: Cell<bool>,
    prepares: Cell<usize>,
    programs: Cell<usize>,
    accepts: Cell<usize>,
}

struct Probe(Rc<Counts>, retinue_render::RenderHost);

impl Application for Probe {
    fn visible(&self) -> bool {
        self.0.visible.get()
    }
    fn keyboard_interactive(&self) -> bool {
        false
    }
    fn pointer_regions(&self) -> Vec<Rect> {
        Vec::new()
    }
    fn deadlines(&self, _: Instant) -> Deadlines {
        Deadlines::default()
    }
    fn tick(&mut self, _: bool) -> SceneRequest {
        SceneRequest::Idle
    }
    fn input(&mut self, _: Input) -> SceneRequest {
        SceneRequest::Idle
    }
    fn poll_prepare(&mut self, _: (u32, u32), _: u32) -> Result<Poll<()>, String> {
        self.0.prepares.set(self.0.prepares.get() + 1);
        Ok(Poll::Ready(()))
    }
    fn frame_program(&self) -> Result<Arc<retinue_frame::sections::Sections>, String> {
        self.0.programs.set(self.0.programs.get() + 1);
        Ok(Arc::default())
    }
    fn presented(&mut self) {
        self.0.accepts.set(self.0.accepts.get() + 1);
    }
    fn render_host(&self) -> retinue_render::RenderHost {
        self.1.clone()
    }
}

impl Session {
    fn pump_until(&mut self, ready: impl Fn(&Surface) -> bool) {
        let deadline = Instant::now() + Duration::from_secs(5);
        while !ready(&self.state) {
            assert!(
                !self.state.closed && Instant::now() < deadline,
                "KWin did not advance"
            );
            self.events
                .dispatch(Some(Duration::from_millis(50)), &mut self.state)
                .unwrap();
            self.state.finish_render(&self.qh).unwrap();
        }
    }
}

fn exhaust(s: &mut Surface) {
    s.repaint.invalidate(Damage::Full);
    let size = crate::presentation_buffers::buffer_size(s.size, s.scale).unwrap();
    // Commit without dispatching releases. The client must treat all submitted
    // buffers as busy even on a compositor that imports SHM immediately.
    while let Some(slot) = s
        .buffers
        .acquire(&s.shm, size, wl_shm::Format::Argb8888, false)
        .unwrap()
    {
        s.buffers
            .buffer(slot)
            .attach_to(s.layer.wl_surface())
            .unwrap();
        s.layer.commit();
    }
    assert_eq!(s.buffers.len(), 3);
    assert!(!s.buffers.drawable());
    s.draw().unwrap();
    assert!(s.awaiting_slot);
    for _ in 0..64 {
        s.preparation.request(s.app.input(Input::Motion(10., 10.)));
        s.draw().unwrap();
    }
}

#[test]
#[ignore = "isolated KWin; make test-frame-overlay"]
fn release_resize_and_unmap_under_backpressure() {
    assert_eq!(
        std::env::var("WAYLAND_DISPLAY").as_deref(),
        Ok("retinue-test")
    );
    let counts = Rc::new(Counts::default());
    let host = retinue_render::RenderHost::new(retinue_render::HostPolicy::overlay());
    let (_ping, wake) = crate::schedule::make_ping().unwrap();
    let mut session = connect("test", Box::new(Probe(counts.clone(), host)), wake, None).unwrap();
    counts.visible.set(true);
    session.state.sync_mapping();
    session.pump_until(|s| s.configured);

    exhaust(&mut session.state);
    assert_eq!(
        (
            counts.prepares.get(),
            counts.programs.get(),
            counts.accepts.get()
        ),
        (1, 1, 0)
    );
    session.pump_until(|s| s.buffers.drawable());
    session.state.draw().unwrap();
    session.pump_until(|s| s.rendering.is_none() && !s.frame_pending);
    assert_eq!((counts.prepares.get(), counts.accepts.get()), (1, 1));

    exhaust(&mut session.state);
    OverlayLayerState::top_left((340, 110)).apply(&session.state.layer);
    session.state.layer.commit();
    session.pump_until(|s| s.size == (340, 110));
    assert!(!session.state.awaiting_slot && session.state.buffers.is_empty());
    session.state.draw().unwrap();
    session.pump_until(|s| s.rendering.is_none() && !s.frame_pending);
    assert_eq!((counts.prepares.get(), counts.accepts.get()), (3, 2));

    exhaust(&mut session.state);
    counts.visible.set(false);
    session.state.sync_mapping();
    assert!(!session.state.awaiting_slot && session.state.buffers.is_empty());
    counts.visible.set(true);
    session.state.sync_mapping();
    session.pump_until(|s| s.configured && s.size != (340, 110));
    session.state.draw().unwrap();
    session.pump_until(|s| s.rendering.is_none() && !s.frame_pending);
    assert_eq!((counts.prepares.get(), counts.accepts.get()), (5, 3));
}
