use smithay_client_toolkit::reexports::calloop::{LoopHandle, RegistrationToken};
use std::os::fd::{AsFd, OwnedFd};
use std::time::{Duration, Instant};
use x11rb::connection::Connection;
use x11rb::protocol::Event;
use x11rb::protocol::xproto::{
    Atom, AtomEnum, ChangeWindowAttributesAux, ClientMessageEvent, ConnectionExt as _, EventMask,
    Window,
};
use x11rb::rust_connection::RustConnection;

/// One observer per overlay. X11 activation and the native editor's keyboard
/// focus are distinct; the client combines them according to its own policy.
pub struct GameFocus {
    class: &'static str,
    detector: Option<FocusDetector>,
    registration: Option<RegistrationToken>,
    next: Instant,
    pid: Option<u32>,
    window: Option<Window>,
}

impl GameFocus {
    pub fn new(class: &'static str) -> Self {
        Self {
            class,
            detector: None,
            registration: None,
            next: Instant::now(),
            pid: None,
            window: None,
        }
    }

    pub fn attach<T: 'static>(&mut self, handle: &LoopHandle<'_, T>) {
        self.attach_display(handle, None);
    }

    pub fn attach_display<T: 'static>(
        &mut self,
        handle: &LoopHandle<'_, T>,
        display: Option<&str>,
    ) {
        if self.detector.is_some() {
            return;
        }
        if let Some(old) = self.registration.take() {
            handle.remove(old);
        }
        if Instant::now() < self.next {
            return;
        }
        let Ok(detector) = FocusDetector::connect_display(self.class, display) else {
            self.disconnected();
            return;
        };
        if let Ok(fd) = detector.watch_active_window() {
            self.registration = crate::surface::wake_on_readable(handle, fd).ok();
        }
        self.detector = Some(detector);
    }

    fn disconnected(&mut self) {
        self.detector = None;
        self.window = None;
        self.next = Instant::now() + Duration::from_secs(1);
    }

    pub fn deadline(&self) -> Instant {
        self.next
    }

    pub fn invalidate(&mut self) {
        if self.detector.is_some() {
            self.next = Instant::now();
        }
    }

    /// An independent read may queue a notification behind our event fd.
    pub fn probe(&mut self) -> Option<&FocusDetector> {
        self.invalidate();
        self.detector.as_ref()
    }

    pub fn sample(&mut self, pid: Option<u32>) -> Option<Window> {
        let detector = self.detector.as_ref()?;
        let now = Instant::now();
        let mut budget = 128;
        match detector.drain(&mut budget) {
            Err(_) => {
                self.disconnected();
                return None;
            }
            Ok(false) if self.pid == pid && now < self.next => return self.window,
            _ => {}
        }
        self.pid = pid;
        // Synchronous replies also drain the socket into x11rb's event queue.
        // Don't sleep on an unreadable fd with a stale sample. Bound bursts so
        // other event sources still run and fail closed until focus settles.
        for _ in 0..2 {
            let sample = detector.active_game_window(pid);
            match detector.drain(&mut budget) {
                Ok(false) => {
                    self.window = sample;
                    self.next = now + Duration::from_millis(100);
                    return sample;
                }
                Ok(true) if budget > 0 => continue,
                Ok(true) => break,
                Err(_) => {
                    self.disconnected();
                    return None;
                }
            }
        }
        self.next = now + Duration::from_millis(1);
        self.window = None;
        None
    }
}

pub struct FocusDetector {
    connection: RustConnection,
    root: Window,
    active_window_atom: Atom,
    pid_atom: Atom,
    class: String,
}

impl FocusDetector {
    pub fn connect(class: &str) -> Result<Self, Box<dyn std::error::Error>> {
        Self::connect_display(class, None)
    }

    pub fn connect_display(
        class: &str,
        display: Option<&str>,
    ) -> Result<Self, Box<dyn std::error::Error>> {
        let (connection, screen) = RustConnection::connect(display)?;
        let root = connection.setup().roots[screen].root;
        let active_window_atom = intern_atom(&connection, b"_NET_ACTIVE_WINDOW")?;
        let pid_atom = intern_atom(&connection, b"_NET_WM_PID")?;
        Ok(Self {
            connection,
            root,
            active_window_atom,
            pid_atom,
            class: class.to_ascii_lowercase(),
        })
    }

    pub fn is_active(&self, expected_pid: Option<u32>) -> bool {
        self.active_game_window(expected_pid).is_some()
    }

    /// Wake the host on desktop changes, even when no game input is routed to it.
    /// Keep periodic verification for late window metadata or a missing subscription.
    fn watch_active_window(&self) -> Result<OwnedFd, Box<dyn std::error::Error>> {
        let fd = self.connection.stream().as_fd().try_clone_to_owned()?;
        self.connection
            .change_window_attributes(
                self.root,
                &ChangeWindowAttributesAux::new().event_mask(EventMask::PROPERTY_CHANGE),
            )?
            .check()?;
        Ok(fd)
    }

    /// Coalesce notifications. The active window itself is authoritative, not
    /// the ordering of notifications from a focus handoff.
    fn drain(&self, budget: &mut usize) -> Result<bool, x11rb::errors::ConnectionError> {
        let mut changed = false;
        while *budget > 0 {
            let Some(event) = self.connection.poll_for_event()? else {
                return Ok(changed);
            };
            *budget -= 1;
            if let Event::PropertyNotify(event) = event
                && event.window == self.root
                && event.atom == self.active_window_atom
            {
                changed = true;
            }
        }
        Ok(true)
    }

    pub fn active_game_window(&self, expected_pid: Option<u32>) -> Option<Window> {
        self.active_window()
            .filter(|&window| self.is_game_window(window, expected_pid))
    }

    pub fn request_game_focus_at_pointer(
        &self,
        expected_pid: Option<u32>,
    ) -> Result<bool, Box<dyn std::error::Error>> {
        let mut parent = self.root;
        for _ in 0..8 {
            let pointer = self.connection.query_pointer(parent)?.reply()?;
            if !pointer.same_screen || pointer.child == x11rb::NONE {
                return Ok(false);
            }
            let window = pointer.child;
            if self.is_game_window(window, expected_pid) {
                let request = ClientMessageEvent::new(
                    32,
                    window,
                    self.active_window_atom,
                    [1, x11rb::CURRENT_TIME, 0, 0, 0],
                );
                self.connection
                    .send_event(
                        false,
                        self.root,
                        EventMask::SUBSTRUCTURE_REDIRECT | EventMask::SUBSTRUCTURE_NOTIFY,
                        request,
                    )?
                    .check()?;
                self.connection.flush()?;
                return Ok(true);
            }
            parent = window;
        }
        Ok(false)
    }

    fn active_window(&self) -> Option<Window> {
        self.connection
            .get_property(
                false,
                self.root,
                self.active_window_atom,
                AtomEnum::WINDOW,
                0,
                1,
            )
            .ok()?
            .reply()
            .ok()?
            .value32()?
            .next()
            .filter(|window| *window != x11rb::NONE)
    }

    fn is_game_window(&self, window: Window, expected_pid: Option<u32>) -> bool {
        let pid_matches =
            expected_pid.is_some_and(|expected| self.window_pid(window) == Some(expected));
        pid_matches
            || self
                .window_classes(window)
                .any(|class| class.eq_ignore_ascii_case(&self.class))
    }

    fn window_pid(&self, window: Window) -> Option<u32> {
        self.connection
            .get_property(false, window, self.pid_atom, AtomEnum::CARDINAL, 0, 1)
            .ok()?
            .reply()
            .ok()?
            .value32()?
            .next()
    }

    fn window_classes(&self, window: Window) -> impl Iterator<Item = String> {
        let value = self
            .connection
            .get_property(false, window, AtomEnum::WM_CLASS, AtomEnum::STRING, 0, 1024)
            .ok()
            .and_then(|cookie| cookie.reply().ok())
            .map(|reply| reply.value)
            .unwrap_or_default();
        value
            .split(|byte| *byte == 0)
            .filter(|class| !class.is_empty())
            .map(|class| String::from_utf8_lossy(class).to_ascii_lowercase())
            .collect::<Vec<_>>()
            .into_iter()
    }
}

fn intern_atom(
    connection: &RustConnection,
    name: &[u8],
) -> Result<Atom, Box<dyn std::error::Error>> {
    Ok(connection.intern_atom(false, name)?.reply()?.atom)
}
