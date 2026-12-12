use smithay_client_toolkit::{
    delegate_shm,
    shm::{Shm, ShmHandler},
};
use std::{num::NonZeroU32, sync::Arc};
use wayland_client::{
    Connection, Dispatch, EventQueue, Proxy, QueueHandle,
    backend::{Backend, ObjectId},
    globals::{GlobalListContents, registry_queue_init},
    protocol::{wl_registry, wl_shm, wl_surface},
};
use winit::{
    raw_window_handle::{HasDisplayHandle, HasWindowHandle, RawDisplayHandle, RawWindowHandle},
    window::Window,
};

pub(super) enum Surface {
    Wayland(Wayland),
    Other(softbuffer::Surface<Arc<dyn Window>, Arc<dyn Window>>),
}

impl Surface {
    pub fn leases(&self) -> bool {
        matches!(self, Self::Wayland(_))
    }

    pub fn lease(&mut self) -> Result<Option<crate::presentation_buffers::Lease>, String> {
        let Self::Wayland(surface) = self else {
            return Err("surface does not support mapping leases".into());
        };
        // Prefer any writable target. Import the latest only when it already
        // exists separately; a possible transfer must not force a new backing.
        Ok(surface
            .acquire(false)?
            .and_then(|slot| surface.buffers.detach(slot)))
    }

    pub fn present(
        &mut self,
        lease: crate::presentation_buffers::Lease,
        damage: &retinue_render::damage::Region,
    ) -> Result<bool, String> {
        let Self::Wayland(surface) = self else {
            return Err("surface does not support mapping leases".into());
        };
        surface.commit(lease, damage)
    }

    pub fn waiting(&self) -> bool {
        match self {
            Self::Wayland(surface) => surface.wake.as_ref().is_some_and(|wake| wake.waiting()),
            Self::Other(_) => false,
        }
    }

    pub fn new(window: Arc<dyn Window>) -> Result<Self, String> {
        if matches!(
            window.display_handle().map_err(|e| e.to_string())?.as_raw(),
            RawDisplayHandle::Wayland(_)
        ) {
            return Wayland::new(window).map(Self::Wayland);
        }
        let context = softbuffer::Context::new(window.clone()).map_err(|e| e.to_string())?;
        softbuffer::Surface::new(&context, window)
            .map(Self::Other)
            .map_err(|e| e.to_string())
    }
    pub fn resize(&mut self, width: NonZeroU32, height: NonZeroU32) -> Result<(), String> {
        match self {
            Self::Wayland(surface) => {
                surface.resize(width, height);
                Ok(())
            }
            Self::Other(surface) => surface.resize(width, height).map_err(|e| e.to_string()),
        }
    }
    pub fn borrowed(&mut self) -> Result<Borrowed<'_>, String> {
        let Self::Other(surface) = self else {
            return Err("mapped window requires a presentation lease".into());
        };
        surface
            .buffer_mut()
            .map(Borrowed)
            .map_err(|e| e.to_string())
    }
}

pub(super) struct Borrowed<'a>(softbuffer::Buffer<'a, Arc<dyn Window>, Arc<dyn Window>>);
impl Borrowed<'_> {
    pub fn age(&self) -> u8 {
        self.0.age()
    }
    pub fn pixels(&mut self) -> &mut [u8] {
        bytemuck::cast_slice_mut(&mut self.0)
    }
    pub fn present(self, damage: &retinue_render::damage::Region) -> Result<(), String> {
        let rects = damage
            .rects()
            .iter()
            .filter_map(|r| {
                Some(softbuffer::Rect {
                    x: r.x,
                    y: r.y,
                    width: NonZeroU32::new(r.width)?,
                    height: NonZeroU32::new(r.height)?,
                })
            })
            .collect::<Vec<_>>();
        self.0
            .present_with_damage(&rects)
            .map_err(|e| e.to_string())
    }
}

struct State {
    shm: Shm,
}
impl ShmHandler for State {
    fn shm_state(&mut self) -> &mut Shm {
        &mut self.shm
    }
}
delegate_shm!(State);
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

pub struct Wayland {
    wake: Option<crate::presentation_buffers::readiness::QueueWake>,
    buffers: crate::presentation_buffers::Buffers,
    surface: wl_surface::WlSurface,
    events: EventQueue<State>,
    state: State,
    connection: Connection,
    size: (u32, u32),
    window: Arc<dyn Window>,
}

impl Wayland {
    pub fn new(window: Arc<dyn Window>) -> Result<Self, String> {
        let RawDisplayHandle::Wayland(display) =
            window.display_handle().map_err(|e| e.to_string())?.as_raw()
        else {
            return Err("not a Wayland display".into());
        };
        let RawWindowHandle::Wayland(handle) =
            window.window_handle().map_err(|e| e.to_string())?.as_raw()
        else {
            return Err("not a Wayland window".into());
        };
        // Keep the owning window alive until all foreign proxies and mappings are dropped.
        let backend = unsafe { Backend::from_foreign_display(display.display.as_ptr().cast()) };
        let connection = Connection::from_backend(backend);
        let (globals, events) =
            registry_queue_init::<State>(&connection).map_err(|e| e.to_string())?;
        let shm = Shm::bind(&globals, &events.handle()).map_err(|e| e.to_string())?;
        let id = unsafe {
            ObjectId::from_ptr(
                wl_surface::WlSurface::interface(),
                handle.surface.as_ptr().cast(),
            )
        }
        .map_err(|e| e.to_string())?;
        let surface = wl_surface::WlSurface::from_id(&connection, id).map_err(|e| e.to_string())?;
        Ok(Self {
            wake: None,
            buffers: Default::default(),
            surface,
            events,
            state: State { shm },
            connection,
            size: (0, 0),
            window,
        })
    }
    pub fn resize(&mut self, width: NonZeroU32, height: NonZeroU32) {
        if self.size != (width.get(), height.get()) {
            if let Some(wake) = &self.wake {
                wake.cancel();
            }
            self.buffers.clear();
            self.size = (width.get(), height.get());
        }
    }
    #[cfg(feature = "profiling")]
    pub fn lease(
        &mut self,
        preserve_source: bool,
    ) -> Result<Option<crate::presentation_buffers::Lease>, String> {
        Ok(self
            .acquire(preserve_source)?
            .and_then(|index| self.buffers.detach_with_source(index, preserve_source)))
    }
    /// A successful commit is host acceptance, not a presentation timestamp.
    pub fn commit(
        &mut self,
        lease: crate::presentation_buffers::Lease,
        damage: &retinue_render::damage::Region,
    ) -> Result<bool, String> {
        let Some(index) = self.buffers.restore(lease) else {
            return Ok(false);
        };
        self.buffers.present(index, &self.surface, damage, || {
            self.window.pre_present_notify()
        })?;
        self.flush()?;
        Ok(true)
    }
    #[cfg(feature = "profiling")]
    pub fn sync_server(&self) -> Result<(), String> {
        self.connection
            .roundtrip()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    fn acquire(&mut self, preserve_source: bool) -> Result<Option<usize>, String> {
        self.events
            .dispatch_pending(&mut self.state)
            .map_err(|e| e.to_string())?;
        let acquire = |this: &mut Self| {
            this.buffers.acquire(
                &this.state.shm,
                this.size,
                wl_shm::Format::Xrgb8888,
                preserve_source,
            )
        };
        let index = if let Some(index) = acquire(self)? {
            index
        } else {
            if self.wake.is_none() {
                let window = self.window.clone();
                self.wake = Some(
                    crate::presentation_buffers::readiness::QueueWake::new(
                        self.connection.backend(),
                        move || window.request_redraw(),
                    )
                    .map_err(|e| e.to_string())?,
                );
            }
            self.wake
                .as_ref()
                .unwrap()
                .arm()
                .map_err(|e| e.to_string())?;
            // A release may have been dispatched just before the waiter was armed.
            let Some(index) = acquire(self)? else {
                return Ok(None);
            };
            index
        };
        if let Some(wake) = &self.wake {
            wake.cancel();
        }
        Ok(Some(index))
    }

    fn flush(&self) -> Result<(), String> {
        match self.connection.flush() {
            Ok(()) => {}
            Err(wayland_client::backend::WaylandError::Io(e))
                if e.kind() == std::io::ErrorKind::WouldBlock => {}
            Err(e) => return Err(e.to_string()),
        }
        Ok(())
    }
}
