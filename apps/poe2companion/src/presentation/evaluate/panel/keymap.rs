use super::*;
use crate::domain::preferences::keys::{Keys, Shortcut};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Page {
    #[default]
    General,
    Offers,
    Chat,
}

impl Page {
    pub(super) fn keys(self) -> &'static [Shortcut] {
        match self {
            Self::General => &Shortcut::GENERAL,
            Self::Offers => &Shortcut::TRADE[..6],
            Self::Chat => &Shortcut::TRADE[6..],
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Action {
    Open,
    Show(Page),
    Listen(Shortcut),
    Reset,
    Cancel,
    Save,
}

#[derive(Default)]
pub struct Editor {
    pub draft: Keys,
    pub page: Page,
    pub listening: Option<Shortcut>,
    pub error: Option<String>,
    pub position: Option<(u32, u32)>,
}

impl PanelArtwork {
    pub(super) fn paint_keymap(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        editor: &Editor,
        size: (u32, u32),
        s: f32,
    ) {
        let width = px(446, s);
        let height = px(377, s);
        let max = (size.0.saturating_sub(width), size.1.saturating_sub(height));
        let (x, y) = editor.position.unwrap_or((max.0 / 2, max.1 / 2));
        let rect = Rect {
            x: x.min(max.0),
            y: y.min(max.1),
            width,
            height,
        };
        let body = self.window(p, input, rect, "Keyboard shortcuts", "poe.keymap", s);
        let area = |x, y, w, h| Rect {
            x: body.x + px(x, s),
            y: body.y + px(y, s),
            width: px(w, s),
            height: px(h, s),
        };
        for (x, page, title) in [
            (8, Page::General, "General"),
            (153, Page::Offers, "Trade offers"),
            (298, Page::Chat, "Trade chat"),
        ] {
            self.button(
                p,
                area(x, 4, 140, 32),
                Target::Keymap(Action::Show(page)),
                title,
                input,
                s,
            );
            if page == editor.page {
                fill(p, area(x + 5, 34, 130, 2), ACCENT);
            }
        }
        for (i, &key) in editor.page.keys().iter().enumerate() {
            let y = 42 + i as u32 * 36;
            if i % 2 == 0 {
                fill(p, area(8, y, 430, 36), rgba(28, 27, 23, 255));
            }
            self.label(p, area(18, y, 189, 36), key.title(), 14. * s, INK, true);
            let active = editor.listening == Some(key);
            let title = if active {
                "Press shortcut...".into()
            } else {
                editor.draft.get(key).label()
            };
            self.button(
                p,
                area(212, y, 226, 36),
                Target::Keymap(Action::Listen(key)),
                &title,
                input,
                s,
            );
            if active {
                fill(p, area(218, y + 33, 214, 2), ACCENT);
            }
        }
        if let Some(message) = &editor.error {
            self.label(
                p,
                area(8, 260, 430, 36),
                message,
                12. * s,
                rgba(249, 149, 114, 255),
                false,
            );
        } else if editor.page == Page::General {
            self.label(p, area(18, 260, 189, 36), "Settings", 14. * s, INK, true);
            self.label(p, area(212, 260, 226, 36), "F9", 14. * s, MUTED, false);
        }
        for (x, action, title) in [
            (8, Action::Reset, "Defaults"),
            (153, Action::Cancel, "Cancel"),
            (298, Action::Save, "Save"),
        ] {
            self.button(
                p,
                area(x, 306, 140, 34),
                Target::Keymap(action),
                title,
                input,
                s,
            );
        }
    }
}
