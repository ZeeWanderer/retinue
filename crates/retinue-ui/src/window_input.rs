use std::os::fd::{AsFd, OwnedFd};
use x11rb::{
    connection::Connection,
    protocol::{
        Event,
        xproto::{ConnectionExt as _, GrabMode, Keycode, Window},
    },
    rust_connection::RustConnection,
    wrapper::ConnectionExt as _,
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

impl Press {
    pub fn belongs_to(&self, window: Option<Window>) -> bool {
        window == Some(self.window)
    }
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
    pending: Vec<Press>,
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
            pending: Vec::new(),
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
        self.bind(None, &[])?;
        self.keys = keys;
        Ok(())
    }

    pub fn bind(&mut self, window: Option<Window>, enabled: &[usize]) -> Result<(), String> {
        if self.window == window && self.enabled == enabled {
            return Ok(());
        }
        for &id in enabled {
            self.keys
                .get(id)
                .ok_or("invalid window input binding")?
                .as_ref()
                .map_err(Clone::clone)?;
        }
        let rejected = self.bind_available(window, enabled)?;
        if rejected.is_empty() {
            return Ok(());
        }
        self.bind_available(None, &[])?;
        Err(format!("unavailable window input bindings: {rejected:?}"))
    }

    /// Update only changed passive grabs. Return conflicts per logical binding;
    /// a key is usable only if all of its lock combinations succeeded.
    pub fn bind_available(
        &mut self,
        window: Option<Window>,
        enabled: &[usize],
    ) -> Result<Vec<usize>, String> {
        let enabled = if window.is_some() { enabled } else { &[] };
        if self.window == window && self.enabled == enabled {
            return Ok(Vec::new());
        }
        if window.is_some_and(|id| self.connection.setup().roots.iter().any(|s| s.root == id)) {
            return Err("window input cannot bind desktop-wide shortcuts".into());
        }
        let mut rejected = Vec::new();
        let mut next = Vec::<usize>::with_capacity(enabled.len());
        for &id in enabled {
            let key = self.keys.get(id).ok_or("invalid window input binding")?;
            if key.is_err() || next.iter().any(|&other| self.keys[other] == *key) {
                rejected.push(id);
            } else {
                next.push(id);
            }
        }
        let same_window = self.window == window;
        if let Some(old) = self.window {
            for &id in &self.enabled {
                if same_window && next.iter().any(|&i| self.keys[i] == self.keys[id]) {
                    continue;
                }
                self.release(old, id)?;
            }
        }
        let mut checks = Vec::new();
        if let Some(window) = window {
            for &id in &next {
                if same_window && self.enabled.iter().any(|&i| self.keys[i] == self.keys[id]) {
                    continue;
                }
                let &(key, modifiers) = self.keys[id].as_ref().expect("validated key");
                for locks in lock_masks() {
                    let cookie = self
                        .connection
                        .grab_key(
                            false,
                            window,
                            modifiers | locks,
                            key,
                            GrabMode::ASYNC,
                            GrabMode::ASYNC,
                        )
                        .map_err(|e| e.to_string())?;
                    checks.push((id, cookie));
                }
            }
        }
        // One reply fences all preceding void requests instead of asking the
        // server to synchronize for every lock variant of every chord.
        self.connection.sync().map_err(|e| e.to_string())?;
        let mut rollback = Vec::new();
        for (id, cookie) in checks {
            if let Err(error) = cookie.check() {
                if !matches!(error, x11rb::errors::ReplyError::X11Error(_)) {
                    return Err(error.to_string());
                }
                if !rollback.contains(&id) {
                    rollback.push(id);
                }
            }
        }
        if !rollback.is_empty() {
            for &id in &rollback {
                self.release(window.expect("grabbed window"), id)?;
            }
            self.connection.sync().map_err(|e| e.to_string())?;
            next.retain(|id| !rollback.contains(id));
            rejected.extend(rollback);
        }
        // The sync can move KeyPress events off the readable fd. Preserve
        // only uninterrupted bindings; never retarget an old press.
        let mut queued = self.presses()?;
        queued.retain(|p| same_window && next.contains(&p.binding));
        self.pending = queued;
        self.window = window;
        self.enabled = next;
        Ok(rejected)
    }

    pub fn has_pending(&self) -> bool {
        !self.pending.is_empty()
    }

    pub fn poll(&mut self) -> Result<Vec<usize>, String> {
        self.presses()
            .map(|events| events.into_iter().map(|event| event.binding).collect())
    }

    pub fn presses(&mut self) -> Result<Vec<Press>, String> {
        let mut pressed = std::mem::take(&mut self.pending);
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

    fn release(&self, window: Window, id: usize) -> Result<(), String> {
        let &(key, modifiers) = self.keys[id].as_ref().expect("bound key");
        for locks in lock_masks() {
            self.connection
                .ungrab_key(key, window, modifiers | locks)
                .map_err(|e| e.to_string())?
                .ignore_error();
        }
        Ok(())
    }
}

impl Drop for WindowInput {
    fn drop(&mut self) {
        // The event loop can still own a duplicate of the connection fd.
        if let Some(window) = self.window {
            for &id in &self.enabled {
                let _ = self.release(window, id);
            }
            let _ = self.connection.flush();
        }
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
