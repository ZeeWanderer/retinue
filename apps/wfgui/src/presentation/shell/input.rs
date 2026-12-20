use super::*;
use retinue_ui::{
    desktop::scroll_input, desktop::winit::cursor::CursorIcon, desktop::winit::event::ButtonSource,
    desktop::winit::event::ElementState, desktop::winit::event::MouseButton,
    desktop::winit::event::WindowEvent, desktop::winit::window::Window, input::Button,
    input::PointerPhase,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum PressOwner {
    Chrome(Control),
    Page,
    Rail,
}

impl Shell {
    pub(super) fn wheel_step(&self) -> f32 {
        60.0 * self.scale()
    }

    pub(super) fn center_wheel(&mut self, input: ScrollInput) -> Damage {
        match self.page {
            Page::Settings => self.settings.scroll_by(input),
            Page::Foundry => self.foundry.scroll_by(input),
            _ => self.pages.scroll_by(false, input),
        }
        // Several fractional wheel updates can arrive before one redraw.
        // Only direct manipulation needs a new layout in the input handler.
        if !input.is_direct() {
            return Damage::None;
        }
        let now = input.timestamp();
        let damage = match self.page {
            Page::Settings => self.settings.tick(now),
            Page::Foundry => self.foundry.tick(now),
            _ => self.pages.tick(now).0,
        };
        self.page_damage(damage)
    }

    pub(super) fn chrome_blocked(&self) -> bool {
        self.settings.modal.is_some() || self.foundry.popup_open() || self.pages.ui.modal_open()
    }

    pub(super) fn hit(&self, position: (f64, f64)) -> Option<Control> {
        if self.chrome_blocked() {
            return None;
        }
        let key = self.composition.hit_test(position)?;
        composition::CONTROLS
            .into_iter()
            .find(|control| composition::control_key(*control) == key)
    }

    pub(super) fn page_input_center(&self) -> retinue_render::Rect {
        match self.page {
            Page::Settings => self.settings.presented_center(),
            Page::Foundry => self.foundry.presented_center(),
            _ => None,
        }
        .unwrap_or(self.geometry.center)
    }

    fn page_position(&self) -> (f64, f64) {
        let center = self.page_input_center();
        (
            self.pointer.0 - center.x as f64,
            self.pointer.1 - center.y as f64,
        )
    }

    fn rail_position(&self) -> (f64, f64) {
        (
            self.pointer.0 - self.geometry.right.x as f64,
            self.pointer.1 - self.geometry.right.y as f64,
        )
    }

    fn dismiss_popup_press(&mut self) -> bool {
        if self
            .pages
            .dismiss_popups_at(self.page_position(), self.rail_position())
            || (self.page == Page::Foundry && self.foundry.dismiss_popup_at(self.page_position()))
        {
            self.cancel_pointer();
            true
        } else {
            false
        }
    }

    pub(super) fn open_context_menu(&mut self, keyboard: bool) -> bool {
        let opened = if keyboard {
            if self.keyboard != KeyboardOwner::Page {
                return false;
            }
            if self.page == Page::Foundry {
                self.foundry.keyboard_context_menu()
            } else {
                self.pages.keyboard_context_menu()
            }
        } else {
            self.geometry
                .center
                .contains(self.pointer.0, self.pointer.1)
                && if self.page == Page::Foundry {
                    self.foundry.context_menu(self.page_position())
                } else {
                    self.pages.context_menu()
                }
        };
        if opened {
            self.take_keyboard(KeyboardOwner::Page);
        }
        opened
    }

    pub fn resize_direction(&self, position: (f64, f64)) -> Option<ResizeDirection> {
        if self.maximized || self.fullscreen {
            return None;
        }
        let (x, y) = position;
        let edge = self.px(5.0) as f64;
        let corner = self.px(10.0) as f64;
        let w = self.size.0 as f64;
        let h = self.size.1 as f64;
        if x < 0.0 || y < 0.0 || x >= w || y >= h {
            return None;
        }
        use ResizeDirection::*;
        match (x < corner, x >= w - corner, y < corner, y >= h - corner) {
            (true, _, true, _) if x < edge || y < edge => Some(NorthWest),
            (_, true, true, _) if x >= w - edge || y < edge => Some(NorthEast),
            (true, _, _, true) if x < edge || y >= h - edge => Some(SouthWest),
            (_, true, _, true) if x >= w - edge || y >= h - edge => Some(SouthEast),
            _ if x < edge => Some(West),
            _ if x >= w - edge => Some(East),
            _ if y < edge => Some(North),
            _ if y >= h - edge => Some(South),
            _ => None,
        }
    }

    pub(super) fn cursor(&self) -> CursorIcon {
        if self.foundry.popup_open() {
            return self.foundry.cursor();
        }
        use ResizeDirection::*;
        match self.resize_direction(self.pointer) {
            Some(North | South) => CursorIcon::NsResize,
            Some(East | West) => CursorIcon::EwResize,
            Some(NorthEast | SouthWest) => CursorIcon::NeswResize,
            Some(NorthWest | SouthEast) => CursorIcon::NwseResize,
            _ if self.hover.is_some_and(|hover| self.control_enabled(hover))
                || self.settings.hover.is_some() =>
            {
                CursorIcon::Pointer
            }
            _ if self.page == Page::Foundry
                && self
                    .geometry
                    .center
                    .contains(self.pointer.0, self.pointer.1) =>
            {
                self.foundry.cursor()
            }
            _ if self.geometry.right.contains(self.pointer.0, self.pointer.1) => {
                self.pages.rail.cursor()
            }
            _ if !matches!(self.page, Page::Foundry | Page::Settings)
                && self
                    .geometry
                    .center
                    .contains(self.pointer.0, self.pointer.1) =>
            {
                self.pages.ui.cursor()
            }
            _ => CursorIcon::Default,
        }
    }

    pub(super) fn cancel_pointer(&mut self) {
        self.composition.pointer(self.pointer, PointerPhase::Cancel);
        self.hover = None;
        self.press = None;
        self.tooltip = false;
        self.settings.cancel_pointer();
        self.foundry.cancel_pointer();
        self.pages.cancel_pointer();
    }

    pub(super) fn pointer_move(&mut self, position: (f64, f64)) -> Damage {
        self.pointer = position;
        let dispatch = self.composition.pointer(position, PointerPhase::Move);
        let hover = if !self.chrome_blocked() && self.resize_direction(position).is_none() {
            self.composition.input_control(dispatch.pointer_hit)
        } else {
            None
        };
        let changed = hover != self.hover;
        let old_hover = self.hover;
        let was_tooltip = self.tooltip;
        if changed {
            self.hover = hover;
            self.hover_since = Instant::now();
            self.tooltip = false;
        }
        let page = match self.page {
            Page::Settings => self.settings.pointer_move(self.page_position()),
            Page::Foundry => self.foundry.pointer_move(self.page_position()),
            _ => self.pages.pointer(false, self.page_position()),
        };
        let rail = self.pages.pointer(true, self.rail_position());
        if changed && was_tooltip {
            return Damage::Full;
        }
        let chrome = if changed {
            self.controls()
                .into_iter()
                .filter(|(c, _, _)| Some(*c) == old_hover || Some(*c) == hover)
                .fold(Damage::None, |damage, (control, rect, _)| {
                    let rect = if control.page().is_some() {
                        Rect {
                            x: self.geometry.left.x,
                            width: self.geometry.left.width,
                            ..rect
                        }
                    } else {
                        rect
                    };
                    damage.union(Damage::rect(rect.expanded(self.px(2.0))))
                })
        } else {
            Damage::None
        };
        chrome
            .union(self.page_damage(page))
            .union(self.composition.invalidate(composition::RIGHT, rail))
    }

    pub(super) fn pointer_button(&mut self, down: bool, now: Instant) -> Damage {
        if !down {
            match self.press.take() {
                Some(PressOwner::Chrome(owner)) => {
                    let dispatch = self
                        .composition
                        .pointer(self.pointer, PointerPhase::Up(Button::Primary));
                    if !self.chrome_blocked()
                        && self.composition.input_control(dispatch.activated) == Some(owner)
                    {
                        self.activate(owner, now);
                    }
                }
                Some(PressOwner::Rail) => {
                    if self.chrome_blocked() {
                        self.pages.rail.cancel_pointer();
                    } else {
                        self.pages.pointer(true, self.rail_position());
                        self.pages.button(true, false);
                    }
                }
                Some(PressOwner::Page) => return self.page_button(false),
                None => {
                    self.composition
                        .pointer(self.pointer, PointerPhase::Up(Button::Primary));
                    return Damage::None;
                }
            }
            return Damage::Full;
        }
        self.focus_visible.pointer_down();
        if self.dismiss_popup_press() {
            return Damage::Full;
        }
        if (self.settings.modal.is_some() || self.pages.ui.modal_open())
            && !self
                .geometry
                .center
                .contains(self.pointer.0, self.pointer.1)
        {
            return Damage::None;
        }
        if self.geometry.right.contains(self.pointer.0, self.pointer.1) {
            if !self.rail_focusable() {
                return Damage::None;
            }
            self.take_keyboard(KeyboardOwner::Rail);
            self.press = Some(PressOwner::Rail);
            self.pages.pointer(true, self.rail_position());
            self.pages.button(true, true);
            return Damage::Full;
        }
        if self.foundry.popup_open()
            || self
                .geometry
                .center
                .contains(self.pointer.0, self.pointer.1)
        {
            self.press = Some(PressOwner::Page);
            self.take_keyboard(KeyboardOwner::Page);
            return self.page_button(true);
        }
        let dispatch = self
            .composition
            .pointer(self.pointer, PointerPhase::Down(Button::Primary));
        self.press = self
            .composition
            .input_control(dispatch.target)
            .filter(|control| self.control_enabled(*control))
            .map(PressOwner::Chrome);
        if let Some(PressOwner::Chrome(control)) = self.press {
            self.set_focus(Some(Focus::Chrome(control)));
        }
        Damage::Full
    }

    fn page_button(&mut self, down: bool) -> Damage {
        let damage = match self.page {
            Page::Settings => self.settings.pointer_button(self.page_position(), down),
            Page::Foundry => self.foundry.pointer_button(self.page_position(), down),
            _ => {
                self.pages.pointer(false, self.page_position());
                self.pages.button(false, down);
                Damage::Full
            }
        };
        self.page_damage(damage)
    }

    fn apply_window_action(&mut self, window: &dyn Window) {
        match self.window_action.take() {
            Some(Control::Minimize) => window.set_minimized(true),
            Some(Control::Maximize) => window.set_maximized(!window.is_maximized()),
            Some(Control::Smaller | Control::Larger) => {
                let (width, height) = self.minimum_size();
                let minimum = retinue_ui::desktop::winit::dpi::LogicalSize::new(width, height);
                window.set_min_surface_size(Some(minimum.into()));
                let size = window
                    .surface_size()
                    .to_logical::<u32>(window.scale_factor());
                if !window.is_maximized() && (size.width < width || size.height < height) {
                    let _ = window.request_surface_size(
                        retinue_ui::desktop::winit::dpi::LogicalSize::new(
                            size.width.max(width),
                            size.height.max(height),
                        )
                        .into(),
                    );
                }
            }
            _ => (),
        }
    }

    pub fn event(&mut self, event: &WindowEvent, window: &dyn Window) -> Damage {
        if let WindowEvent::Ime(event) = event {
            return self.input_method_event(event);
        }
        let previous = self.focus_visible;
        let keyboard = self.keyboard;
        match event {
            WindowEvent::Focused(active) => {
                if self.window_focused && !active {
                    self.foundry.close_popup();
                    self.pages.dismiss_context_menu();
                }
                self.window_focused = *active;
                self.focus_visible.set_active(*active);
                self.pages.ui.focus_visible.set_active(*active);
                self.pages.rail.focus_visible.set_active(*active);
            }
            WindowEvent::PointerButton {
                primary: true,
                state: ElementState::Pressed,
                ..
            } => self.focus_visible.pointer_down(),
            _ => (),
        }
        let damage = self.handle_event(event, window);
        if previous != self.focus_visible || keyboard != self.keyboard {
            Damage::Full
        } else {
            damage
        }
    }

    fn handle_event(&mut self, event: &WindowEvent, window: &dyn Window) -> Damage {
        // Button events carry their own position, even without a preceding move.
        let motion = match event {
            WindowEvent::PointerEntered {
                primary: true,
                position,
                ..
            }
            | WindowEvent::PointerMoved {
                primary: true,
                position,
                ..
            }
            | WindowEvent::PointerButton {
                primary: true,
                position,
                ..
            } if self.pointer != (position.x, position.y)
                || matches!(event, WindowEvent::PointerEntered { .. }) =>
            {
                let cursor = self.cursor();
                let damage = self.pointer_move((position.x, position.y));
                if cursor != self.cursor() || matches!(event, WindowEvent::PointerEntered { .. }) {
                    window.set_cursor(self.cursor().into());
                }
                damage
            }
            _ => Damage::None,
        };
        let damage = self.dispatch_event(event, window);
        self.apply_window_action(window);
        motion.union(damage)
    }

    fn dispatch_event(&mut self, event: &WindowEvent, window: &dyn Window) -> Damage {
        let now = Instant::now();
        self.maximized = window.is_maximized();
        self.fullscreen = window.fullscreen().is_some();
        match event {
            WindowEvent::SurfaceResized(_) | WindowEvent::ScaleFactorChanged { .. } => {
                window.set_cursor(self.cursor().into());
                Damage::Full
            }
            WindowEvent::PointerButton {
                primary: true,
                button: ButtonSource::Mouse(MouseButton::Right),
                state: ElementState::Pressed,
                ..
            } => {
                if self.dismiss_popup_press() {
                    return Damage::Full;
                }
                if self.open_context_menu(false) {
                    Damage::rect(self.geometry.center)
                } else {
                    Damage::None
                }
            }
            WindowEvent::PointerLeft { primary: true, .. } | WindowEvent::Focused(false) => {
                if matches!(event, WindowEvent::Focused(false)) {
                    self.modifiers = ModifiersState::empty();
                }
                self.cancel_pointer();
                self.last_title_press = None;
                Damage::Full
            }
            WindowEvent::ModifiersChanged(modifiers) => {
                self.modifiers = modifiers.state();
                Damage::None
            }
            WindowEvent::PointerButton {
                state,
                primary: true,
                button: ButtonSource::Mouse(MouseButton::Left) | ButtonSource::Touch { .. },
                ..
            } => {
                let down = *state == ElementState::Pressed;
                if down && !self.foundry.popup_open() {
                    if let Some(direction) = self.resize_direction(self.pointer) {
                        self.cancel_pointer();
                        if let Err(error) = window.drag_resize_window(direction) {
                            eprintln!("wfgui: cannot resize window: {error}");
                        }
                        return Damage::None;
                    }
                    if self.settings.modal.is_none()
                        && self
                            .composition
                            .window_action(
                                self.pointer,
                                retinue_ui::semantics::WindowCapabilities::DESKTOP,
                            )
                            .is_some_and(|(_, action)| {
                                action == retinue_ui::semantics::WindowAction::Move
                            })
                        && self.hit(self.pointer).is_none()
                    {
                        let double = self.last_title_press.is_some_and(|(time, p)| {
                            now.saturating_duration_since(time) <= Duration::from_millis(450)
                                && (p.0 - self.pointer.0).hypot(p.1 - self.pointer.1)
                                    <= self.px(5.0) as f64
                        });
                        self.last_title_press = if double {
                            None
                        } else {
                            Some((now, self.pointer))
                        };
                        if double {
                            window.set_maximized(!window.is_maximized());
                        } else if let Err(error) = window.drag_window() {
                            eprintln!("wfgui: cannot move window: {error}");
                        }
                        return Damage::None;
                    }
                }
                self.pointer_button(down, now)
            }
            WindowEvent::MouseWheel { delta, .. }
                if self
                    .geometry
                    .center
                    .contains(self.pointer.0, self.pointer.1)
                    && !self.geometry.right.contains(self.pointer.0, self.pointer.1) =>
            {
                self.center_wheel(scroll_input(*delta, self.wheel_step(), now, window))
            }
            WindowEvent::MouseWheel { delta, .. }
                if self.geometry.right.contains(self.pointer.0, self.pointer.1) =>
            {
                let input = scroll_input(*delta, self.wheel_step(), now, window);
                self.pages.scroll_by(true, input);
                if input.is_direct() {
                    self.pages.tick(now);
                    Damage::rect(self.geometry.right)
                } else {
                    Damage::None
                }
            }
            WindowEvent::KeyboardInput {
                event,
                is_synthetic: false,
                ..
            } if event.state == ElementState::Pressed => {
                self.key_pressed(event.logical_key.as_ref(), event.repeat)
            }
            _ => Damage::None,
        }
    }
}
