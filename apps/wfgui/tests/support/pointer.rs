use wayland_client::{
    Connection, Dispatch, EventQueue, QueueHandle, delegate_noop,
    globals::{GlobalListContents, registry_queue_init},
    protocol::{
        wl_pointer::{Axis, AxisSource, ButtonState},
        wl_registry,
    },
};
use wayland_protocols_wlr::virtual_pointer::v1::client::{
    zwlr_virtual_pointer_manager_v1::ZwlrVirtualPointerManagerV1,
    zwlr_virtual_pointer_v1::ZwlrVirtualPointerV1,
};

struct State;
impl Dispatch<wl_registry::WlRegistry, GlobalListContents> for State {
    fn event(
        _: &mut Self,
        _: &wl_registry::WlRegistry,
        _: wl_registry::Event,
        _: &GlobalListContents,
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
    }
}
delegate_noop!(State: ignore ZwlrVirtualPointerManagerV1);
delegate_noop!(State: ignore ZwlrVirtualPointerV1);

pub(super) struct Pointer {
    connection: Connection,
    _queue: EventQueue<State>,
    device: ZwlrVirtualPointerV1,
    clock: std::time::Instant,
}
impl Pointer {
    pub fn headless() -> Self {
        let private = std::env::var_os("RETINUE_TEST_POINTER_DIR")
            .expect("use the private headless window runner");
        assert_eq!(Some(private), std::env::var_os("XDG_RUNTIME_DIR"));
        assert_eq!(std::env::var("WLR_BACKENDS").as_deref(), Ok("headless"));
        let display = std::env::var("WAYLAND_DISPLAY").unwrap();
        assert!(!display.contains('/') && std::env::var_os("WAYLAND_SOCKET").is_none());
        let connection = Connection::connect_to_env().unwrap();
        let (globals, queue) = registry_queue_init::<State>(&connection).unwrap();
        let q = queue.handle();
        let manager = globals
            .bind::<ZwlrVirtualPointerManagerV1, _, _>(&q, 1..=2, ())
            .unwrap();
        let device = manager.create_virtual_pointer(None, &q, ());
        connection.roundtrip().unwrap();
        Self {
            connection,
            _queue: queue,
            device,
            clock: std::time::Instant::now(),
        }
    }
    pub fn position(&self, x: u32, y: u32, size: (u32, u32)) {
        self.device.motion_absolute(
            self.clock.elapsed().as_millis() as u32,
            x,
            y,
            size.0,
            size.1,
        );
        self.frame();
    }
    pub fn click(&self) {
        for state in [ButtonState::Pressed, ButtonState::Released] {
            self.device
                .button(self.clock.elapsed().as_millis() as u32, 0x110, state);
            self.frame();
        }
    }
    pub fn wheel(&self, steps: i32) {
        self.device.axis_source(AxisSource::Wheel);
        self.device.axis_discrete(
            self.clock.elapsed().as_millis() as u32,
            Axis::VerticalScroll,
            10. * f64::from(steps),
            steps,
        );
        self.frame();
    }
    fn frame(&self) {
        self.device.frame();
        self.connection.flush().unwrap();
    }
}
