use super::*;
use crate::presentation::notes::{Action, EDIT_ROWS, Field, Notes, PAGE_SIZE, Page};

impl PanelArtwork {
    pub(crate) fn scroll_notes(&self, input: &mut Interaction, amount: f64) -> bool {
        let Some(notes) = input.notes.as_mut() else {
            return false;
        };
        let changed = Self::wheel_offset(
            &mut input.wheel,
            Target::Note(Action::Open),
            &mut notes.scroll,
            self.note_scroll_max,
            amount,
        );
        if changed
            && let Some(Target::NoteField(Field::Line(i))) = input.focus
            && !(notes.scroll..notes.scroll + EDIT_ROWS).contains(&i)
        {
            input.focus = None;
            input.selecting = false;
        }
        changed
    }

    pub(super) fn paint_notes(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        notes: &Notes,
        size: (u32, u32),
        s: f32,
    ) {
        self.note_scroll_max = 0;
        let reader = matches!(notes.page, Page::Read | Page::Preview);
        let width = px(532, s)
            .max(if reader { size.0 * 4 / 5 } else { 0 })
            .min(size.0);
        let logical_height = match notes.page {
            Page::Library => 140 + 30 * notes.book.notes.len().clamp(2, PAGE_SIZE) as u32,
            Page::Unavailable => 132,
            _ => 440,
        };
        let height = px(logical_height, s)
            .max(if reader { size.1 * 4 / 5 } else { 0 })
            .min(size.1);
        let max = (size.0 - width, size.1 - height);
        let (x, y) = notes.position.unwrap_or((max.0 / 2, max.1 / 2));
        let panel = Rect {
            x: x.min(max.0),
            y: y.min(max.1),
            width,
            height,
        };
        let caption = match notes.page {
            Page::Edit => "Edit note",
            Page::Read | Page::Preview => &notes.draft.title,
            _ => "Notes and images",
        };
        let body = self.window(p, input, panel, caption, "poe.notes", s);
        let area = |x, y, w, h| Rect {
            x: body.x + px(x, s),
            y: body.y + px(y, s),
            width: px(w, s),
            height: px(h, s),
        };
        let footer = Rect {
            x: body.x + px(8, s),
            y: body.y + body.height - px(36, s),
            width: body.width - px(16, s),
            height: px(30, s),
        };
        let control = |this: &mut Self, p: &mut Canvas, rect, action, label: &str| {
            this.button(p, rect, Target::Note(action), label, input, s)
        };
        let field = |this: &mut Self, p: &mut Canvas, r, f, value: &str, hint: &str| {
            this.text_field(p, r, Target::NoteField(f), value, hint, true, input, s)
        };
        match notes.page {
            Page::Library => {
                control(
                    self,
                    p,
                    area(8, 6, 275, 31),
                    Action::ToggleWheel,
                    &format!(
                        "{} wheel: {}",
                        input
                            .keys
                            .get(crate::domain::preferences::keys::Shortcut::Notes)
                            .label(),
                        if notes.enabled { "on" } else { "off" }
                    ),
                );
                control(self, p, area(382, 6, 142, 31), Action::New, "Add note");
                let rows = &notes.book.notes;
                if rows.is_empty() {
                    self.label(
                        p,
                        area(8, 56, 516, 40),
                        "No notes yet",
                        15. * s,
                        MUTED,
                        false,
                    );
                }
                for (slot, (i, note)) in rows
                    .iter()
                    .enumerate()
                    .skip(notes.start)
                    .take(PAGE_SIZE)
                    .enumerate()
                {
                    let rect = area(8, 44 + slot as u32 * 30, 516, 30);
                    let target = Target::Note(Action::Show(i));
                    self.hits.push(Hit { rect, target });
                    if input.hover == Some(target) {
                        fill(p, rect, rgba(49, 46, 36, 255));
                    }
                    let icon = if note.icon.is_empty() {
                        (i + 1).to_string()
                    } else {
                        note.icon.clone()
                    };
                    self.label(p, cell(rect, 0., 0.1), &icon, 13. * s, ACCENT, false);
                    self.label(p, cell(rect, 0.1, 0.8), &note.title, 14. * s, INK, true);
                    self.label(
                        p,
                        cell(rect, 0.8, 1.),
                        if note.image { "Image" } else { "Markdown" },
                        12. * s,
                        MUTED,
                        false,
                    );
                }
                if notes.start > 0 {
                    control(
                        self,
                        p,
                        cell(footer, 0., 0.25),
                        Action::Page(-1),
                        "Previous",
                    );
                }
                if notes.start + PAGE_SIZE < rows.len() {
                    control(self, p, cell(footer, 0.75, 1.), Action::Page(1), "Next");
                }
                let count = match rows.len() {
                    0 => String::new(),
                    1 => "1 note".to_owned(),
                    n if n <= PAGE_SIZE => format!("{n} notes"),
                    n => format!(
                        "{} - {} of {n}",
                        notes.start + 1,
                        (notes.start + PAGE_SIZE).min(n)
                    ),
                };
                self.label(p, cell(footer, 0.25, 0.75), &count, 12. * s, MUTED, false);
            }
            Page::Edit => {
                let note = &notes.draft;
                field(
                    self,
                    p,
                    area(10, 8, 302, 28),
                    Field::Title,
                    &note.title,
                    "Name",
                );
                field(
                    self,
                    p,
                    area(319, 8, 67, 28),
                    Field::Icon,
                    &note.icon,
                    "Icon",
                );
                control(
                    self,
                    p,
                    area(390, 6, 134, 32),
                    Action::Kind,
                    if note.image { "Image" } else { "Markdown" },
                );
                self.label(
                    p,
                    area(6, 39, 518, 25),
                    if note.image {
                        "Local image"
                    } else {
                        "Markdown"
                    },
                    12. * s,
                    ACCENT,
                    true,
                );
                self.note_scroll_max = note.lines.len().saturating_sub(EDIT_ROWS);
                let start = notes.scroll.min(self.note_scroll_max);
                for (row, (i, line)) in note
                    .lines
                    .iter()
                    .enumerate()
                    .skip(start)
                    .take(EDIT_ROWS)
                    .enumerate()
                {
                    let y = 66 + row as u32 * 25;
                    let hint = if note.image {
                        "/path/to/image.png"
                    } else if i == 0 {
                        "Note text"
                    } else {
                        ""
                    };
                    let r = area(10, y, 510, 25);
                    let target = Target::NoteField(Field::Line(i));
                    if input.focus == Some(target) {
                        field(self, p, r, Field::Line(i), line, hint);
                    } else {
                        self.hits.push(Hit { rect: r, target });
                        fill(
                            p,
                            r,
                            if input.hover == Some(target) {
                                rgba(42, 40, 34, 255)
                            } else {
                                rgba(22, 21, 18, 255)
                            },
                        );
                        p.clip(r, |p| {
                            p.draw_text_vertically_centered(
                                &self.ui,
                                TextLine::new(r.x + px(4, s), r.y, r.height),
                                12. * s,
                                if line.is_empty() { hint } else { line },
                                if line.is_empty() { MUTED } else { INK },
                            )
                        });
                    }
                }
                if !note.image && note.lines.len() < EDIT_ROWS {
                    let y = 66 + note.lines.len() as u32 * 25;
                    let r = area(10, y, 510, 341 - y);
                    fill(p, r, rgba(22, 21, 18, 255));
                    self.hits.push(Hit {
                        rect: r,
                        target: Target::NoteField(Field::Line(note.lines.len() - 1)),
                    });
                }
                control(self, p, cell(footer, 0., 0.29), Action::Back, "Cancel");
                control(
                    self,
                    p,
                    cell(footer, 0.36, 0.64),
                    Action::Preview,
                    "Preview",
                );
                control(self, p, cell(footer, 0.71, 1.), Action::Save, "Save");
            }
            Page::Read | Page::Preview => {
                let content = Rect {
                    x: body.x + px(16, s),
                    y: body.y + px(12, s),
                    width: body.width - px(32, s),
                    height: body.height - px(82, s),
                };
                if notes.draft.image {
                    match &notes.picture {
                        Some(Ok(picture)) => p.draw_image_contained(
                            picture,
                            content.x,
                            content.y,
                            content.width,
                            content.height,
                        ),
                        Some(Err(error)) => self.label(p, content, error, 14. * s, ACCENT, false),
                        None => self.label(p, content, "Loading image...", 14. * s, MUTED, false),
                    }
                } else {
                    self.paint_note_text(p, content, notes, s);
                }
                if notes.page == Page::Preview {
                    control(
                        self,
                        p,
                        cell(footer, 0., 0.24),
                        Action::Back,
                        "Back to editor",
                    );
                    control(self, p, cell(footer, 0.76, 1.), Action::Save, "Save");
                } else {
                    control(self, p, cell(footer, 0., 0.20), Action::Open, "All notes");
                    if notes.current.is_some_and(|i| i > 0) {
                        control(
                            self,
                            p,
                            cell(footer, 0.21, 0.38),
                            Action::Move(-1),
                            "Move up",
                        );
                    }
                    if notes
                        .current
                        .is_some_and(|i| i + 1 < notes.book.notes.len())
                    {
                        control(
                            self,
                            p,
                            cell(footer, 0.38, 0.55),
                            Action::Move(1),
                            "Move down",
                        );
                    }
                    control(self, p, cell(footer, 0.60, 0.79), Action::Edit, "Edit");
                    control(
                        self,
                        p,
                        cell(footer, 0.80, 1.),
                        Action::Delete,
                        if notes.confirm {
                            "Confirm delete"
                        } else {
                            "Delete"
                        },
                    );
                }
            }
            Page::Unavailable => {}
        }
        if let Some(error) = &notes.error {
            self.label(
                p,
                Rect {
                    y: footer.y - px(29, s),
                    ..footer
                },
                error,
                12. * s,
                rgba(249, 149, 114, 255),
                false,
            );
        }
    }

    fn paint_note_text(&mut self, p: &mut Canvas, area: Rect, notes: &Notes, s: f32) {
        let step = px(26, s).max(1);
        let visible = (area.height / step).max(1) as usize;
        let mut lines = Vec::new();
        for block in &notes.blocks {
            let (color, font, size) = if block.heading {
                (ACCENT, &self.ui_bold, 18. * s)
            } else if block.code {
                (BLUE, &self.ui, 14. * s)
            } else {
                (INK, &self.ui, 15. * s)
            };
            let width = area.width.saturating_sub(px(12, s)).max(1) as f32;
            lines.extend(
                wrap_text(font, &block.text, size, width)
                    .into_iter()
                    .map(|text| (text, color, font, size)),
            );
        }
        self.note_scroll_max = lines.len().saturating_sub(visible);
        let first = notes.scroll.min(self.note_scroll_max);
        if self.note_scroll_max > 0 {
            let handle = (area.height * visible as u32 / lines.len() as u32)
                .max(px(14, s))
                .min(area.height);
            let offset = ((area.height - handle) as usize * first / self.note_scroll_max) as u32;
            fill(
                p,
                Rect {
                    x: area.x + area.width - px(4, s),
                    y: area.y + offset,
                    width: px(4, s),
                    height: handle,
                },
                BORDER,
            );
        }
        p.clip(area, |p| {
            for (i, (text, color, font, size)) in
                lines.into_iter().skip(first).take(visible).enumerate()
            {
                p.draw_text_vertically_centered(
                    font,
                    TextLine::new(area.x, area.y + i as u32 * step, step),
                    size,
                    text,
                    color,
                );
            }
        });
    }
}
