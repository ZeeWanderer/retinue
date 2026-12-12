use super::*;
use retinue_ui::desktop::winit::{
    dpi::{PhysicalPosition, PhysicalSize},
    event::Ime,
    window::{ImeCapabilities, ImeEnableRequest, ImeRequest, ImeRequestData, Window},
};

#[derive(Default)]
pub(super) struct Session {
    target: Option<(Page, KeyboardOwner, String)>,
    area: Option<Rect>,
    enabled: bool,
}

impl Shell {
    fn ime_field(&self) -> Option<(&str, Rect)> {
        if !self.window_focused {
            return None;
        }
        let ((name, mut rect), origin) = match self.keyboard {
            KeyboardOwner::Chrome(_) => return None,
            KeyboardOwner::Rail => {
                if self.chrome_blocked() || !self.rail_focusable() {
                    return None;
                }
                (self.pages.rail.ime_field()?, self.geometry.right)
            }
            KeyboardOwner::Page => {
                let field = match self.page {
                    Page::Settings => return None,
                    Page::Foundry => ("", self.foundry.ime_area()?),
                    _ => self.pages.ui.ime_field()?,
                };
                (field, self.geometry.center)
            }
        };
        rect.x += origin.x;
        rect.y += origin.y;
        Some((name, rect))
    }

    fn deliver_ime(
        &mut self,
        (page, owner, key): &(Page, KeyboardOwner, String),
        event: &Ime,
    ) -> bool {
        let controls = match owner {
            KeyboardOwner::Chrome(_) => return false,
            KeyboardOwner::Page if *page == Page::Foundry => return self.foundry.ime(event),
            KeyboardOwner::Page => &mut self.pages.ui,
            KeyboardOwner::Rail => &mut self.pages.rail,
        };
        if !controls.ime(key, event) {
            return false;
        }
        self.pages.dirty = true;
        self.pages.signals();
        self.pages.layout();
        true
    }

    fn same_field(&self, name: Option<&str>) -> bool {
        match &self.ime.target {
            Some((page, owner, id)) => {
                self.page == *page && self.keyboard == *owner && Some(id.as_str()) == name
            }
            None => name.is_none(),
        }
    }

    pub fn sync_input_method(&mut self, window: &dyn Window) -> Damage {
        let field = self.ime_field();
        let area = field.map(|(_, rect)| rect);
        let mut damage = Damage::None;
        if !self.same_field(field.map(|(name, _)| name)) {
            let next = field.map(|(key, _)| (self.page, self.keyboard, key.to_owned()));
            if let Some(old) = self.ime.target.take() {
                let _ = window.request_ime_update(ImeRequest::Disable);
                if self.deliver_ime(&old, &Ime::Disabled) {
                    damage = Damage::Full;
                }
            }
            self.ime.enabled = false;
            self.ime.area = None;
            self.ime.target = next;
        }
        if let Some(r) = area
            && self.ime.area != area
        {
            let data = ImeRequestData::default().with_cursor_area(
                PhysicalPosition::new(r.x, r.y).into(),
                PhysicalSize::new(r.width, r.height).into(),
            );
            let request = if self.ime.area.is_none() {
                ImeRequest::Enable(
                    ImeEnableRequest::new(ImeCapabilities::new().with_cursor_area(), data)
                        .expect("cursor area supplied"),
                )
            } else {
                ImeRequest::Update(data)
            };
            if window.request_ime_update(request).is_ok() {
                self.ime.area = area;
            }
        }
        damage
    }

    pub(super) fn input_method_event(&mut self, event: &Ime) -> Damage {
        if !self.same_field(self.ime_field().map(|(name, _)| name)) {
            return Damage::None;
        }
        if matches!(event, Ime::Enabled | Ime::Disabled) {
            self.ime.enabled = matches!(event, Ime::Enabled);
        } else if !self.ime.enabled {
            return Damage::None;
        }
        let Some(target) = self.ime.target.take() else {
            return Damage::None;
        };
        let changed = self.deliver_ime(&target, event);
        self.ime.target = Some(target);
        if changed { Damage::Full } else { Damage::None }
    }
}
