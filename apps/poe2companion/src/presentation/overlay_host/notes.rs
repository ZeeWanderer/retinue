use super::{Overlay, Target};
use crate::domain::notes::Book;
use crate::presentation::notes::{Action, Field, Notes, Page};

impl Overlay {
    pub(super) fn close_notes(&mut self) {
        self.interaction.radial = None;
        self.interaction.notes = None;
        self.interaction.leave_panel();
        self.interaction.drag = None;
        self.return_focus_requested = self.presentation.keyboard;
    }

    pub(super) fn note_action(&mut self, action: Action) {
        self.interaction.leave_panel();
        self.interaction.close_popup();
        self.return_focus_requested = self.presentation.keyboard;
        if self.interaction.notes.is_none() {
            if action != Action::Open {
                return;
            }
            let book = Book::load();
            self.notebook = book.as_ref().ok().cloned();
            self.interaction.notes =
                Notes::open(&self.gate, book, self.preferences.note_wheel).map(Box::new);
            return;
        }
        let notes = self.interaction.notes.as_mut().unwrap();
        if let Err(message) = notes.act(action, &self.worker.note_images) {
            notes.error = Some(message);
            return;
        }
        if notes.enabled != self.preferences.note_wheel {
            self.preferences.note_wheel = notes.enabled;
            if let Err(message) = self.preferences.save() {
                notes.error = Some(message);
                notes.enabled = !notes.enabled;
                self.preferences.note_wheel = notes.enabled;
            }
        }
        if notes.page != Page::Unavailable {
            self.notebook = Some(notes.book.clone());
        }
    }

    pub(super) fn paste_lines(&mut self, row: usize, text: &str) {
        let range = self.view.editor.selection_range();
        if let Some(notes) = &mut self.interaction.notes
            && let Some((row, caret)) = notes.splice(row, range, text)
        {
            self.begin_edit(Target::NoteField(Field::Line(row)), false);
            self.view.editor.move_caret_to(caret);
        }
    }

    pub(super) fn note_key(
        &mut self,
        symbol: u32,
        control: bool,
        shift: bool,
        alt: bool,
        text: Option<&str>,
    ) {
        let Some(notes) = &mut self.interaction.notes else {
            return;
        };
        if symbol == 0xff1b {
            self.escape();
            return;
        }
        if notes.page != Page::Edit {
            return;
        }
        let Some(Target::NoteField(field)) = self.interaction.focus else {
            return;
        };
        let enter = matches!(symbol, 0xff0d | 0xff8d);
        if enter && control {
            self.note_action(Action::Save);
            return;
        }
        if matches!(symbol, 0xff09 | 0xfe20) || enter && !matches!(field, Field::Line(_)) {
            let next = match (field, shift) {
                (Field::Title, false) | (Field::Line(_), true) => Field::Icon,
                (Field::Icon, false) | (Field::Title, true) => Field::Line(notes.scroll),
                _ => Field::Title,
            };
            self.begin_edit(Target::NoteField(next), false);
            return;
        }
        if let Field::Line(row) = field
            && !notes.draft.image
        {
            let range = self.view.editor.selection_range();
            let len = notes.draft.lines[row].len();
            let next = match symbol {
                0xff0d | 0xff8d => {
                    self.paste_lines(row, "\n");
                    return;
                }
                0xff08 if range == (0..0) && row > 0 => notes.join(row - 1),
                0xffff if range == (len..len) => notes.join(row),
                0xff52 | 0xff54 => {
                    let to = if symbol == 0xff52 {
                        row.saturating_sub(1)
                    } else {
                        (row + 1).min(notes.draft.lines.len() - 1)
                    };
                    notes.reveal(to);
                    let line = &notes.draft.lines[to];
                    Some((to, line.floor_char_boundary(range.start.min(line.len()))))
                }
                _ => None,
            };
            if let Some((row, caret)) = next {
                self.begin_edit(Target::NoteField(Field::Line(row)), false);
                self.view.editor.move_caret_to(caret);
                return;
            }
        }
        if self.view.editor.key(symbol, control, shift) {
            self.sync_editor();
        } else if !control
            && !alt
            && let Some(text) = text
        {
            self.insert_text(text);
        }
    }
}
