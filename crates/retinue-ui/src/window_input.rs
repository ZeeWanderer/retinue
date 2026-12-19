use std::os::fd::{AsFd, OwnedFd};
use x11rb::{
    connection::Connection,
    protocol::{
        Event,
        xproto::{ConnectionExt as _, GrabMode, Keycode, Window},
    },
    rust_connection::RustConnection,
};

pub use x11rb::protocol::xproto::ModMask;

pub struct Binding {
    pub keysym: u32,
    pub modifiers: ModMask,
}

/// A press on the bound window, before the passive grab is released.
pub struct Press {
    pub binding: usize,
    window: Window,
    origin: (i16, i16),
}

/// Tracks only the initiating shortcut, without retaining an active keyboard grab.
pub struct HeldShortcut {
    window: Window,
    binding: usize,
    size: (f32, f32),
    pub origin: (f32, f32),
}

pub struct HoldSample {
    pub displacement: (f32, f32),
    pub down: bool,
}

pub struct WindowInput {
    connection: RustConnection,
    keys: Vec<Result<(Keycode, ModMask), String>>,
    window: Option<Window>,
    enabled: Vec<usize>,
}

impl WindowInput {
    pub fn event_fd(&self) -> std::io::Result<OwnedFd> {
        self.connection.stream().as_fd().try_clone_to_owned()
    }

    pub fn connect(bindings: &[Binding]) -> Result<Self, String> {
        Self::connect_display(None, bindings)
    }

    pub fn connect_display(display: Option<&str>, bindings: &[Binding]) -> Result<Self, String> {
        let (connection, _) = RustConnection::connect(display).map_err(|e| e.to_string())?;
        let mut input = Self {
            connection,
            keys: Vec::new(),
            window: None,
            enabled: Vec::new(),
        };
        input.configure(bindings)?;
        Ok(input)
    }

    /// Keep the registered event fd. Resolve missing symbols only as errors when
    /// their slots are enabled, so an optional key can't disable all input.
    pub fn configure(&mut self, bindings: &[Binding]) -> Result<(), String> {
        let first = self.connection.setup().min_keycode;
        let mapping = self
            .connection
            .get_keyboard_mapping(first, self.connection.setup().max_keycode - first + 1)
            .map_err(|e| e.to_string())?
            .reply()
            .map_err(|e| e.to_string())?;
        let keys = bindings
            .iter()
            .map(|binding| {
                mapping
                    .keysyms
                    .chunks(mapping.keysyms_per_keycode as usize)
                    .position(|symbols| symbols.contains(&binding.keysym))
                    .map(|index| (first + index as u8, binding.modifiers))
                    .ok_or_else(|| format!("keysym {:#x} is unavailable", binding.keysym))
            })
            .collect();
        self.unbind();
        self.keys = keys;
        Ok(())
    }

    pub fn bind(&mut self, window: Option<Window>, enabled: &[usize]) -> Result<(), String> {
        let enabled = if window.is_some() { enabled } else { &[] };
        if self.window == window && self.enabled == enabled {
            return Ok(());
        }
        for &index in enabled {
            self.keys
                .get(index)
                .ok_or("invalid window input binding")?
                .as_ref()
                .map_err(Clone::clone)?;
        }
        self.unbind();
        while self
            .connection
            .poll_for_event()
            .map_err(|e| e.to_string())?
            .is_some()
        {}
        if let Some(window) = window {
            if self
                .connection
                .setup()
                .roots
                .iter()
                .any(|screen| screen.root == window)
            {
                return Err("window input cannot bind desktop-wide shortcuts".into());
            }
            self.window = Some(window);
            for &index in enabled {
                let &(key, modifiers) = self.keys[index].as_ref().expect("validated key");
                self.enabled.push(index);
                for locks in lock_masks() {
                    let result = self
                        .connection
                        .grab_key(
                            false,
                            window,
                            modifiers | locks,
                            key,
                            GrabMode::ASYNC,
                            GrabMode::ASYNC,
                        )
                        .map_err(|e| e.to_string())
                        .and_then(|cookie| cookie.check().map_err(|e| e.to_string()));
                    if let Err(error) = result {
                        self.unbind();
                        return Err(error);
                    }
                }
            }
        }
        Ok(())
    }

    pub fn poll(&mut self) -> Result<Vec<usize>, String> {
        self.presses()
            .map(|events| events.into_iter().map(|event| event.binding).collect())
    }

    pub fn presses(&mut self) -> Result<Vec<Press>, String> {
        let mut pressed = Vec::new();
        while let Some(event) = self
            .connection
            .poll_for_event()
            .map_err(|e| e.to_string())?
        {
            if let Event::KeyPress(event) = event {
                if Some(event.event) != self.window {
                    continue;
                }
                let modifiers = u16::from(event.state) & !(u16::from(ModMask::LOCK | ModMask::M2));
                if let Some(&index) = self.enabled.iter().find(|&&index| {
                    self.keys[index] == Ok((event.detail, ModMask::from(modifiers)))
                }) {
                    pressed.push(Press {
                        binding: index,
                        window: event.event,
                        origin: (event.event_x, event.event_y),
                    });
                }
                // A passive grab becomes active until release; don't hold other game input.
                self.connection
                    .ungrab_keyboard(event.time)
                    .map_err(|e| e.to_string())?;
                self.connection.flush().map_err(|e| e.to_string())?;
            }
        }
        Ok(pressed)
    }

    pub fn begin_hold(&self, press: &Press) -> Result<HeldShortcut, String> {
        if self.window != Some(press.window) || !self.enabled.contains(&press.binding) {
            return Err("shortcut is no longer bound".into());
        }
        let geometry = self
            .connection
            .get_geometry(press.window)
            .map_err(|e| e.to_string())?
            .reply()
            .map_err(|e| e.to_string())?;
        let size = (
            f32::from(geometry.width.max(1)),
            f32::from(geometry.height.max(1)),
        );
        Ok(HeldShortcut {
            window: press.window,
            binding: press.binding,
            size,
            origin: (
                f32::from(press.origin.0) / size.0,
                f32::from(press.origin.1) / size.1,
            ),
        })
    }

    /// Sample while a hold interaction is active. A lost binding cancels, never commits.
    /// Report displacement in game-window pixels relative to the original key press.
    pub fn sample_hold(&self, held: &HeldShortcut) -> Result<Option<HoldSample>, String> {
        if self.window != Some(held.window) || !self.enabled.contains(&held.binding) {
            return Ok(None);
        }
        let code = usize::from(self.keys[held.binding].as_ref().expect("bound key").0);
        let pointer = self
            .connection
            .query_pointer(held.window)
            .map_err(|e| e.to_string())?;
        let keys = self.connection.query_keymap().map_err(|e| e.to_string())?;
        let point = pointer.reply().map_err(|e| e.to_string())?;
        let down = keys.reply().map_err(|e| e.to_string())?.keys[code / 8] & (1 << (code % 8)) != 0;
        let position = (
            f32::from(point.win_x) / held.size.0,
            f32::from(point.win_y) / held.size.1,
        );
        Ok((point.same_screen
            && (0.0..1.0).contains(&position.0)
            && (0.0..1.0).contains(&position.1))
        .then_some(HoldSample {
            displacement: (
                (position.0 - held.origin.0) * held.size.0,
                (position.1 - held.origin.1) * held.size.1,
            ),
            down,
        }))
    }

    fn unbind(&mut self) {
        if let Some(window) = self.window.take() {
            for index in self.enabled.drain(..) {
                let &(key, modifiers) = self.keys[index].as_ref().expect("bound key");
                for locks in lock_masks() {
                    if let Ok(cookie) = self.connection.ungrab_key(key, window, modifiers | locks) {
                        let _ = cookie.check();
                    }
                }
            }
        }
    }
}

impl Drop for WindowInput {
    fn drop(&mut self) {
        self.unbind();
    }
}

fn lock_masks() -> [ModMask; 4] {
    [
        ModMask::default(),
        ModMask::LOCK,
        ModMask::M2,
        ModMask::LOCK | ModMask::M2,
    ]
}
