use std::{
    fs::File,
    os::{fd::AsFd, unix::fs::FileExt},
};
use wayland_client::{
    Connection, Dispatch, EventQueue, QueueHandle, WEnum, delegate_noop,
    globals::{GlobalListContents, registry_queue_init},
    protocol::{wl_buffer, wl_output, wl_registry, wl_shm, wl_shm_pool},
};
use wayland_protocols_wlr::screencopy::v1::client::{
    zwlr_screencopy_frame_v1 as frame, zwlr_screencopy_manager_v1 as manager,
};

struct State {
    shm: wl_shm::WlShm,
    file: File,
    format: Option<wl_shm::Format>,
    stride: usize,
    buffer: Option<wl_buffer::WlBuffer>,
    ready: bool,
}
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
delegate_noop!(State: ignore wl_shm::WlShm);
delegate_noop!(State: ignore wl_shm_pool::WlShmPool);
delegate_noop!(State: ignore wl_buffer::WlBuffer);
delegate_noop!(State: ignore wl_output::WlOutput);
delegate_noop!(State: ignore manager::ZwlrScreencopyManagerV1);
impl Dispatch<frame::ZwlrScreencopyFrameV1, ()> for State {
    fn event(
        s: &mut Self,
        f: &frame::ZwlrScreencopyFrameV1,
        event: frame::Event,
        _: &(),
        _: &Connection,
        q: &QueueHandle<Self>,
    ) {
        match event {
            frame::Event::Buffer {
                format: WEnum::Value(format),
                width,
                height,
                stride,
            } => {
                let length = i32::try_from(u64::from(stride) * u64::from(height)).unwrap();
                s.file.set_len(length as u64).unwrap();
                let pool = s.shm.create_pool(s.file.as_fd(), length, q, ());
                let buffer = pool.create_buffer(
                    0,
                    width as i32,
                    height as i32,
                    stride as i32,
                    format,
                    q,
                    (),
                );
                pool.destroy();
                f.copy(&buffer);
                s.buffer = Some(buffer);
                s.format = Some(format);
                s.stride = stride as usize;
            }
            frame::Event::Ready { .. } => s.ready = true,
            frame::Event::Failed => panic!("compositor refused a headless output sample"),
            _ => (),
        }
    }
}
pub(super) struct Probe {
    queue: EventQueue<State>,
    state: State,
    output: wl_output::WlOutput,
    manager: manager::ZwlrScreencopyManagerV1,
}
impl Probe {
    pub fn new() -> Self {
        let connection = Connection::connect_to_env().unwrap();
        let (globals, queue) = registry_queue_init::<State>(&connection).unwrap();
        let q = queue.handle();
        Self {
            output: globals.bind(&q, 1..=1, ()).unwrap(),
            // Version 1 negotiates a single shm format; deliberately do not request a dmabuf.
            manager: globals.bind(&q, 1..=1, ()).unwrap(),
            state: State {
                shm: globals.bind(&q, 1..=1, ()).unwrap(),
                file: tempfile::tempfile().unwrap(),
                format: None,
                stride: 0,
                buffer: None,
                ready: false,
            },
            queue,
        }
    }
    fn sample(&mut self, x: i32, y: i32, width: i32, height: i32) {
        let f = self.manager.capture_output_region(
            0,
            &self.output,
            x,
            y,
            width,
            height,
            &self.queue.handle(),
            (),
        );
        self.state.ready = false;
        while !self.state.ready {
            self.queue.blocking_dispatch(&mut self.state).unwrap();
        }
        f.destroy();
        self.state.buffer.take().unwrap().destroy();
    }
    pub fn grid_sample(&mut self) -> Vec<u8> {
        // Stay inside the card grid and away from the hovered item.
        self.sample(375, 280, 128, 144);
        let mut bytes = vec![0; self.state.stride * 144];
        self.state.file.read_exact_at(&mut bytes, 0).unwrap();
        for row in bytes.chunks_exact_mut(self.state.stride) {
            row[128 * 4..].fill(0);
            for pixel in row[..128 * 4].chunks_exact_mut(4) {
                pixel[3] = 0;
            }
        }
        bytes
    }
    pub fn pixel(&mut self, x: i32, y: i32) -> [u8; 3] {
        self.sample(x, y, 1, 1);
        let mut bytes = [0; 4];
        self.state.file.read_exact_at(&mut bytes, 0).unwrap();
        let [b, g, r, _] = bytes;
        match self.state.format.unwrap() {
            wl_shm::Format::Argb8888 | wl_shm::Format::Xrgb8888 => [r, g, b],
            wl_shm::Format::Abgr8888 | wl_shm::Format::Xbgr8888 => [b, g, r],
            other => panic!("unsupported test output format: {other:?}"),
        }
    }
}
