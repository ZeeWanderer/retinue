use super::radial::Sector;
use crate::domain::notes::{
    Book, MAX_LINE_BYTES, MAX_LINES, MAX_TEXT_BYTES, Note, Picture, Request,
};
use retinue_client::reload::{Gate, Interaction};
use std::{ops::Range, sync::Arc};
use tokio::sync::{mpsc, oneshot};

mod markdown;
#[cfg(test)]
mod tests;
pub(super) use markdown::Block;

pub const PAGE_SIZE: usize = 10;
pub const EDIT_ROWS: usize = 11;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Action {
    Open,
    ToggleWheel,
    New,
    Show(usize),
    Edit,
    Save,
    Delete,
    Move(i8),
    Page(i8),
    Kind,
    Preview,
    Back,
}
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Field {
    Title,
    Icon,
    Line(usize),
}

impl Field {
    pub fn valid(self, value: &str) -> bool {
        !value.chars().any(char::is_control)
            && match self {
                Self::Title => value.chars().count() <= 64,
                Self::Icon => value.chars().count() <= 3,
                Self::Line(_) => value.len() <= MAX_LINE_BYTES,
            }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Page {
    Library,
    Read,
    Edit,
    Preview,
    Unavailable,
}

pub struct Notes {
    _hold: Interaction,
    pub book: Arc<Book>,
    pub enabled: bool,
    pub page: Page,
    pub current: Option<usize>,
    pub draft: Note,
    pub start: usize,
    pub scroll: usize,
    pub position: Option<(u32, u32)>,
    pub confirm: bool,
    pub error: Option<String>,
    pub blocks: Vec<Block>,
    pub picture: Option<Picture>,
    loading: Option<oneshot::Receiver<Picture>>,
}

impl Notes {
    pub fn open(gate: &Gate, loaded: Result<Arc<Book>, String>, enabled: bool) -> Option<Self> {
        let hold = gate.try_interaction()?;
        let (book, page, error) = match loaded {
            Ok(book) => (book, Page::Library, None),
            Err(message) => (
                Arc::default(),
                Page::Unavailable,
                Some(format!("Cannot load notes: {message}")),
            ),
        };
        Some(Self {
            _hold: hold,
            book,
            enabled,
            page,
            error,
            current: None,
            draft: Note::default(),
            start: 0,
            scroll: 0,
            position: None,
            confirm: false,
            blocks: Vec::new(),
            picture: None,
            loading: None,
        })
    }

    pub fn sectors(&self) -> Vec<Sector<Action>> {
        if self.page == Page::Unavailable {
            return Vec::new();
        }
        let mut slots: Vec<_> = self
            .book
            .notes
            .iter()
            .take(PAGE_SIZE)
            .enumerate()
            .map(|(i, n)| Sector {
                title: n.title.clone(),
                mark: if n.icon.trim().is_empty() {
                    (i + 1).to_string()
                } else {
                    n.icon.clone()
                },
                action: Action::Show(i),
            })
            .collect();
        if self.book.notes.len() > PAGE_SIZE {
            slots.push(Sector {
                title: "All notes".into(),
                mark: "...".into(),
                action: Action::Open,
            });
        }
        slots.push(Sector {
            title: "Add note".into(),
            mark: "+".into(),
            action: Action::New,
        });
        slots
    }

    pub fn field(&mut self, field: Field) -> Option<&mut String> {
        if self.page != Page::Edit {
            return None;
        }
        match field {
            Field::Title => Some(&mut self.draft.title),
            Field::Icon => Some(&mut self.draft.icon),
            Field::Line(i) => self.draft.lines.get_mut(i),
        }
    }

    pub fn reveal(&mut self, line: usize) {
        self.scroll = self
            .scroll
            .min(line)
            .max((line + 1).saturating_sub(EDIT_ROWS));
    }

    pub fn splice(
        &mut self,
        row: usize,
        selection: Range<usize>,
        text: &str,
    ) -> Option<(usize, usize)> {
        if self.page != Page::Edit || self.draft.image {
            return None;
        }
        let line = self.draft.lines.get(row)?;
        let left = line.get(..selection.start)?;
        let right = line.get(selection.end..)?;
        let text = text
            .replace("\r\n", "\n")
            .replace('\r', "\n")
            .replace('\t', "    ");
        let mut replacement = text.split('\n').map(str::to_owned).collect::<Vec<_>>();
        replacement.first_mut()?.insert_str(0, left);
        let caret = replacement.last()?.len();
        replacement.last_mut()?.push_str(right);
        let end = row + replacement.len() - 1;
        let total = self.draft.lines.iter().map(String::len).sum::<usize>() - line.len()
            + replacement.iter().map(String::len).sum::<usize>();
        if self.draft.lines.len() + replacement.len() > MAX_LINES + 1
            || total > MAX_TEXT_BYTES
            || replacement.iter().any(|l| !Field::Line(row).valid(l))
        {
            self.error = Some("Text exceeds the note limits or contains control characters".into());
            return None;
        }
        self.draft.lines.splice(row..=row, replacement);
        self.error = None;
        self.reveal(end);
        Some((end, caret))
    }

    pub fn join(&mut self, first: usize) -> Option<(usize, usize)> {
        let lines = &mut self.draft.lines;
        let caret = lines.get(first)?.len();
        if caret + lines.get(first + 1)?.len() > MAX_LINE_BYTES {
            return None;
        }
        let next = lines.remove(first + 1);
        lines[first].push_str(&next);
        self.reveal(first);
        Some((first, caret))
    }

    pub fn poll_picture(&mut self) -> bool {
        let Some(rx) = &mut self.loading else {
            return false;
        };
        let result = match rx.try_recv() {
            Ok(result) => result,
            Err(oneshot::error::TryRecvError::Empty) => return false,
            Err(_) => Err("Image loader unavailable".into()),
        };
        self.loading = None;
        self.picture = Some(result);
        true
    }

    fn read(&mut self, page: Page, images: &mpsc::Sender<Request>) {
        self.page = page;
        self.scroll = 0;
        self.blocks.clear();
        self.picture = None;
        self.loading = None;
        if self.draft.image {
            let (tx, rx) = oneshot::channel();
            if images
                .try_send((self.draft.lines[0].clone().into(), tx))
                .is_ok()
            {
                self.loading = Some(rx);
            } else {
                self.picture = Some(Err("Image loader busy. Reopen the note.".into()));
            }
        } else {
            self.blocks = markdown::parse(&self.draft.lines.join("\n"));
        }
    }

    fn store(&mut self, next: Book) -> Result<(), String> {
        next.save(&self.book)?;
        self.book = Arc::new(next);
        Ok(())
    }

    pub fn act(&mut self, action: Action, images: &mpsc::Sender<Request>) -> Result<(), String> {
        if self.page == Page::Unavailable {
            return Ok(());
        }
        let confirmed = std::mem::take(&mut self.confirm);
        self.error = None;
        match action {
            Action::Open => {
                self.page = Page::Library;
                self.picture = None;
                self.loading = None;
                self.blocks.clear();
                self.scroll = 0;
                self.current = None;
            }
            Action::ToggleWheel => self.enabled = !self.enabled,
            Action::Page(delta) => {
                self.start = self
                    .start
                    .saturating_add_signed(delta as isize * PAGE_SIZE as isize)
                    .min(self.book.notes.len().saturating_sub(1) / PAGE_SIZE * PAGE_SIZE);
            }
            Action::New => {
                self.current = None;
                self.draft = Note::default();
                self.page = Page::Edit;
                self.scroll = 0;
            }
            Action::Show(index) => {
                let Some(note) = self.book.notes.get(index) else {
                    return Ok(());
                };
                self.current = Some(index);
                self.draft = note.clone();
                self.read(Page::Read, images);
            }
            Action::Edit => {
                self.page = Page::Edit;
                self.picture = None;
                self.loading = None;
                self.scroll = 0;
            }
            Action::Kind => {
                if !self.draft.image && self.draft.lines.len() > 1 {
                    return Err("Use one line for the image path".into());
                }
                self.draft.image = !self.draft.image;
                self.scroll = 0;
            }
            Action::Preview => {
                self.draft.validate()?;
                self.read(Page::Preview, images);
            }
            Action::Save => {
                self.draft.validate()?;
                let mut next = (*self.book).clone();
                let index = self.current.unwrap_or(next.notes.len());
                if self.current.is_some() {
                    next.notes[index] = self.draft.clone();
                } else {
                    next.notes.push(self.draft.clone());
                }
                self.store(next)?;
                self.start = index / PAGE_SIZE * PAGE_SIZE;
                self.act(Action::Show(index), images)?;
            }
            Action::Delete if !confirmed => self.confirm = true,
            Action::Delete => {
                let Some(i) = self.current else { return Ok(()) };
                let mut next = (*self.book).clone();
                next.notes.remove(i);
                self.store(next)?;
                self.act(Action::Page(0), images)?;
                self.act(Action::Open, images)?;
            }
            Action::Move(delta) => {
                let Some(i) = self.current else { return Ok(()) };
                let to = i.saturating_add_signed(delta as isize);
                if to == i || to >= self.book.notes.len() {
                    return Ok(());
                }
                let mut next = (*self.book).clone();
                next.notes.swap(i, to);
                self.store(next)?;
                self.current = Some(to);
                self.start = to / PAGE_SIZE * PAGE_SIZE;
            }
            Action::Back => {
                if self.page == Page::Preview {
                    self.act(Action::Edit, images)?;
                } else if self.page == Page::Edit
                    && let Some(i) = self.current
                {
                    self.act(Action::Show(i), images)?;
                } else {
                    self.act(Action::Open, images)?;
                }
            }
        }
        Ok(())
    }
}
