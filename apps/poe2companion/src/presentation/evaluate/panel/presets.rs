use super::*;
use crate::{
    domain::presets::{FUNCTION_KEYS, Kind},
    presentation::presets::{Action, Editor, Field},
};

impl PanelArtwork {
    pub(super) fn paint_presets(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        editor: &Editor,
        size: (u32, u32),
        s: f32,
    ) {
        let kind = editor.kind;
        let entries = editor.book.entries(kind);
        let width = px(532, s);
        let height = px(
            if editor.draft.is_some() {
                316
            } else {
                144 + entries.len().max(2) as u32 * 30
            },
            s,
        );
        let max = (size.0.saturating_sub(width), size.1.saturating_sub(height));
        let (x, y) = editor.position.unwrap_or((max.0 / 2, max.1 / 2));
        let rect = Rect {
            x: x.min(max.0),
            y: y.min(max.1),
            width,
            height,
        };
        let caption = if editor.draft.is_some() {
            kind.title()
        } else {
            "Stash searches and commands"
        };
        let body = self.window(p, input, rect, caption, "poe.presets", s);
        let area = |x, y, w, h| Rect {
            x: body.x + px(x, s),
            y: body.y + px(y, s),
            width: px(w, s),
            height: px(h, s),
        };
        let button = |this: &mut Self, p: &mut Canvas, r, action, text: &str| {
            this.button(p, r, Target::Preset(action), text, input, s)
        };
        let label = |this: &Self, p: &mut Canvas, r, text: &str| {
            this.label(p, r, text, 12. * s, ACCENT, true)
        };
        if let Some(draft) = &editor.draft {
            label(self, p, area(6, 2, 520, 22), "Name");
            self.text_field(
                p,
                area(10, 25, 512, 28),
                Target::PresetField(Field::Name),
                &draft.name,
                "Preset name",
                true,
                input,
                s,
            );
            let (field, hint) = if kind == Kind::Command {
                ("Command", "/hideout")
            } else {
                ("Stash search", "Search text or regular expression")
            };
            label(self, p, area(6, 56, 520, 22), field);
            self.text_field(
                p,
                area(10, 79, 512, 28),
                Target::PresetField(Field::Text),
                &draft.text,
                hint,
                true,
                input,
                s,
            );
            label(self, p, area(6, 112, 520, 22), "Copy shortcut");
            for (i, key) in std::iter::once(None)
                .chain(FUNCTION_KEYS.map(Some))
                .enumerate()
            {
                let r = area(10 + i as u32 * 64, 136, 64, 30);
                let title = key.map_or("Off".to_owned(), |n| format!("F{n}"));
                if key.is_none_or(|k| {
                    editor.key_available(k)
                        && input
                            .keys
                            .owner(crate::domain::preferences::keys::Chord::function(k))
                            .is_none()
                }) {
                    button(self, p, r, Action::Key(key), &title);
                    if draft.key == key {
                        fill(p, area(16 + i as u32 * 64, 163, 52, 2), ACCENT);
                    }
                } else {
                    self.label(p, r, &title, 12. * s, BORDER, false);
                }
            }
            if let Some(i) = editor.index {
                if i > 0 {
                    button(self, p, area(8, 175, 106, 30), Action::Move(-1), "Move up");
                }
                if i + 1 < entries.len() {
                    button(
                        self,
                        p,
                        area(114, 175, 106, 30),
                        Action::Move(1),
                        "Move down",
                    );
                }
                button(
                    self,
                    p,
                    area(382, 175, 142, 30),
                    Action::Remove,
                    if editor.confirm {
                        "Confirm delete"
                    } else {
                        "Delete"
                    },
                );
            }
            button(self, p, area(8, 248, 140, 32), Action::Cancel, "Cancel");
            button(self, p, area(384, 248, 140, 32), Action::Save, "Save");
        } else {
            for (i, tab) in [Kind::Stash, Kind::Command].into_iter().enumerate() {
                let x = 8 + i as u32 * 258;
                button(self, p, area(x, 6, 258, 30), Action::Open(tab), tab.title());
                if kind == tab {
                    fill(p, area(x + 5, 34, 248, 2), ACCENT);
                }
            }
            let state = if editor.book.wheel_enabled(kind) {
                "on"
            } else {
                "off"
            };
            button(
                self,
                p,
                area(8, 41, 275, 32),
                Action::Toggle,
                &format!("{} wheel: {state}", input.keys.get(kind.shortcut()).label()),
            );
            if entries.len() < kind.limit() {
                button(
                    self,
                    p,
                    area(384, 41, 140, 32),
                    Action::New,
                    if kind == Kind::Command {
                        "Add command"
                    } else {
                        "Add search"
                    },
                );
            }
            if entries.is_empty() {
                self.label(
                    p,
                    area(8, 83, 516, 32),
                    if kind == Kind::Command {
                        "No saved commands"
                    } else {
                        "No saved searches"
                    },
                    14. * s,
                    MUTED,
                    false,
                );
            }
            for (i, entry) in entries.iter().enumerate() {
                let y = 78 + 30 * i as u32;
                let row = area(8, y, 516, 30);
                if i % 2 == 0 {
                    fill(p, row, rgba(28, 27, 23, 255));
                }
                label(self, p, area(8, y, 32, 30), &(i + 1).to_string());
                self.label(p, area(40, y, 261, 30), &entry.name, 14. * s, INK, true);
                if let Some(n) = entry.key {
                    label(self, p, area(304, y, 48, 30), &format!("F{n}"));
                }
                button(self, p, area(357, y, 80, 30), Action::Edit(i), "Edit");
                button(
                    self,
                    p,
                    area(438, y, 86, 30),
                    Action::Copy(i),
                    if editor.copied == Some(i) {
                        "Copied"
                    } else {
                        "Copy"
                    },
                );
            }
        }
        if let Some(error) = &editor.error {
            let y = if editor.draft.is_some() {
                211
            } else {
                80 + entries.len().max(2) as u32 * 30
            };
            self.label(
                p,
                area(8, y, 516, 29),
                error,
                12. * s,
                rgba(249, 149, 114, 255),
                false,
            );
        }
    }
}
