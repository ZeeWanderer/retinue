use super::*;
use retinue_ui::desktop::winit::keyboard::{Key, NamedKey};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum KeyboardOwner {
    Chrome(Control),
    Page,
    Rail,
}

// A traversal target, never a second copy of a page's current selection.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Focus {
    Chrome(Control),
    Settings(settings::Action),
    Foundry(foundry::Action),
}

impl Shell {
    pub(super) fn rail_focusable(&self) -> bool {
        self.right_available && !self.right_collapsed
    }

    pub(super) fn take_keyboard(&mut self, owner: KeyboardOwner) {
        if owner != KeyboardOwner::Rail {
            self.pages.rail.focus = None;
        }
        if owner != KeyboardOwner::Page {
            self.pages.ui.focus = None;
            self.settings.focus = None;
            if self.foundry.focus.is_some() {
                self.foundry.focus_action(None);
            }
        }
        self.keyboard = owner;
    }

    pub(super) fn focus(&self) -> Option<Focus> {
        match self.keyboard {
            KeyboardOwner::Chrome(c) => Some(Focus::Chrome(c)),
            KeyboardOwner::Page => match self.page {
                Page::Settings => self.settings.focus.map(Focus::Settings),
                Page::Foundry => self.foundry.focus.map(Focus::Foundry),
                _ => None,
            },
            KeyboardOwner::Rail => None,
        }
    }

    pub(super) fn set_focus(&mut self, focus: Option<Focus>) {
        self.take_keyboard(match focus {
            Some(Focus::Chrome(c)) => KeyboardOwner::Chrome(c),
            _ => KeyboardOwner::Page,
        });
        match focus {
            Some(Focus::Settings(action)) => self.settings.focus_action(action),
            Some(Focus::Foundry(action)) => self.foundry.focus_action(Some(action)),
            None => {
                self.settings.focus = None;
                self.foundry.focus_action(None);
                self.pages.ui.focus = None;
            }
            Some(Focus::Chrome(_)) => (),
        }
    }

    pub(super) fn focus_next_group(&mut self) {
        self.focus_visible.keyboard_input();
        if self.chrome_blocked() {
            return;
        }
        match self.keyboard {
            KeyboardOwner::Chrome(_) => {
                self.take_keyboard(KeyboardOwner::Page);
                match self.page {
                    Page::Foundry => {
                        let first = self.foundry.controls().first().map(|(action, _)| *action);
                        self.foundry.focus_action(first);
                    }
                    Page::Settings => self.settings.focus_next(false),
                    _ => self.pages.ui.focus_next(false),
                }
            }
            KeyboardOwner::Page if self.rail_focusable() => {
                self.take_keyboard(KeyboardOwner::Rail);
                self.pages.rail.focus_next(false);
            }
            _ => self.take_keyboard(KeyboardOwner::Chrome(Control::Foundry)),
        }
    }

    pub(super) fn focus_next(&mut self, backwards: bool) {
        self.focus_visible.keyboard_input();
        if self.settings.modal.is_some() {
            self.settings.focus_next(backwards);
            return;
        }
        if self.pages.ui.modal_open() {
            self.pages.ui.focus_next(backwards);
            return;
        }
        let mut order: Vec<_> = [
            Control::Left,
            Control::Smaller,
            Control::Larger,
            Control::Right,
            Control::Minimize,
            Control::Maximize,
            Control::Close,
            Control::Settings,
            Control::Foundry,
            Control::Player,
            Control::Mastery,
            Control::Inventory,
            Control::Relics,
            Control::Market,
            Control::Builds,
        ]
        .into_iter()
        .filter(|c| self.control_enabled(*c))
        .map(Focus::Chrome)
        .collect();
        if self.page == Page::Settings {
            order.extend(
                self.settings
                    .buttons()
                    .into_iter()
                    .filter(|(_, _, enabled)| *enabled)
                    .map(|(a, _, _)| Focus::Settings(a)),
            );
        } else if self.page == Page::Foundry {
            order.extend(
                self.foundry
                    .controls()
                    .into_iter()
                    .map(|(a, _)| Focus::Foundry(a)),
            );
            order.extend(
                self.foundry
                    .item_controls()
                    .into_iter()
                    .map(|(a, _)| Focus::Foundry(a)),
            );
        }
        let current = self.focus();
        let index = order.iter().position(|f| Some(*f) == current);
        let next = match (index, backwards) {
            (Some(i), true) => (i + order.len() - 1) % order.len(),
            (Some(i), false) => (i + 1) % order.len(),
            (None, true) => order.len() - 1,
            (None, false) => 0,
        };
        self.set_focus(Some(order[next]));
    }

    pub(super) fn note_keyboard(&mut self, key: Key<&str>) {
        if !self
            .modifiers
            .intersects(ModifiersState::CONTROL | ModifiersState::ALT | ModifiersState::META)
            && !matches!(
                key,
                Key::Named(
                    NamedKey::Shift
                        | NamedKey::Control
                        | NamedKey::Alt
                        | NamedKey::AltGraph
                        | NamedKey::Meta
                )
            )
        {
            self.focus_visible.keyboard_input();
        }
    }

    pub(super) fn key_pressed(&mut self, key: Key<&str>, repeat: bool) -> Damage {
        if self.chrome_blocked() && self.keyboard != KeyboardOwner::Page {
            self.take_keyboard(KeyboardOwner::Page);
        }
        if key == Key::Named(NamedKey::F6) {
            self.focus_next_group();
            return Damage::Full;
        }
        self.note_keyboard(key.clone());
        if key == Key::Named(NamedKey::ContextMenu)
            || (self.modifiers.shift_key() && key == Key::Named(NamedKey::F10))
        {
            return if self.open_context_menu(true) {
                Damage::rect(self.geometry.center)
            } else {
                Damage::None
            };
        }
        // A shortcut can deliberately transfer focus. An unhandled key cannot.
        if matches!(self.keyboard, KeyboardOwner::Chrome(_))
            && self.modifiers.control_key()
            && key == Key::Character("f")
            && self.page != Page::Settings
        {
            self.take_keyboard(KeyboardOwner::Page);
        }
        let rail = self.keyboard == KeyboardOwner::Rail;
        if rail
            || (self.keyboard == KeyboardOwner::Page
                && !matches!(self.page, Page::Foundry | Page::Settings))
        {
            return if self.pages.key(rail, key, self.modifiers) {
                Damage::Full
            } else {
                Damage::None
            };
        }
        if self.keyboard == KeyboardOwner::Page && self.page == Page::Foundry {
            if repeat
                && self.foundry.popup_open()
                && matches!(key, Key::Named(NamedKey::Enter) | Key::Character(" "))
            {
                return Damage::None;
            }
            if self.foundry.key(key.clone(), self.modifiers) {
                return self.page_damage(Damage::Full);
            }
        }

        let now = Instant::now();
        match key {
            Key::Named(NamedKey::Tab) => self.focus_next(self.modifiers.shift_key()),
            Key::Named(NamedKey::Enter) | Key::Character(" ") if !repeat => match self.focus() {
                Some(Focus::Chrome(control)) => self.activate(control, now),
                Some(Focus::Settings(action)) => self.settings.activate(action),
                Some(Focus::Foundry(action)) => self.foundry.activate(action),
                None => (),
            },
            Key::Named(NamedKey::Escape) if self.page == Page::Settings => {
                self.settings.activate(settings::Action::Cancel)
            }
            Key::Named(
                named @ (NamedKey::PageDown
                | NamedKey::PageUp
                | NamedKey::ArrowDown
                | NamedKey::ArrowUp
                | NamedKey::Home
                | NamedKey::End),
            ) if self.page == Page::Foundry => {
                let delta = match named {
                    NamedKey::PageDown => self.geometry.center.height as f32 * 0.8,
                    NamedKey::PageUp => -(self.geometry.center.height as f32) * 0.8,
                    NamedKey::ArrowDown => 48.0 * self.scale(),
                    NamedKey::ArrowUp => -48.0 * self.scale(),
                    NamedKey::Home => -f32::MAX,
                    _ => f32::MAX,
                };
                self.foundry.scroll_by(ScrollInput::step(delta, now));
            }
            Key::Named(named @ (NamedKey::PageDown | NamedKey::PageUp))
                if self.page == Page::Settings =>
            {
                let height = self.geometry.center.height as f32 * 0.8;
                let delta = if named == NamedKey::PageDown {
                    height
                } else {
                    -height
                };
                self.settings.scroll_by(ScrollInput::step(delta, now));
            }
            Key::Character("r") if self.modifiers.control_key() => match self.page {
                Page::Foundry => self.foundry.activate(foundry::Action::Refresh),
                Page::Settings => self.settings.activate(settings::Action::Refresh),
                _ => self.pages.refresh(),
            },
            _ => return Damage::None,
        }
        Damage::Full
    }
}
