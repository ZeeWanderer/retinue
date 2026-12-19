use super::radial::Sector;
use crate::domain::presets::{Entry, FUNCTION_KEYS, Kind, Presets};
use retinue_client::reload::{Gate, Interaction};

#[derive(Clone, Copy, Debug, Eq, PartialEq, Hash)]
pub enum Field {
    Name,
    Text,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq, Hash)]
pub enum Action {
    Open(Kind),
    Toggle,
    New,
    Edit(usize),
    Copy(usize),
    Save,
    Cancel,
    Remove,
    Move(i8),
    Key(Option<u8>),
}

pub struct Editor {
    _hold: Interaction,
    pub kind: Kind,
    pub book: Presets,
    pub draft: Option<Entry>,
    pub index: Option<usize>,
    pub position: Option<(u32, u32)>,
    pub confirm: bool,
    pub error: Option<String>,
    pub copied: Option<usize>,
}

impl Editor {
    pub fn open(gate: &Gate, book: &Presets, kind: Kind) -> Option<Self> {
        Some(Self {
            _hold: gate.try_interaction()?,
            kind,
            book: book.clone(),
            draft: None,
            index: None,
            position: None,
            confirm: false,
            error: None,
            copied: None,
        })
    }

    pub fn field(&mut self, field: Field) -> Option<&mut String> {
        let draft = self.draft.as_mut()?;
        Some(match field {
            Field::Name => &mut draft.name,
            Field::Text => &mut draft.text,
        })
    }

    pub fn sectors(&self) -> Vec<Sector<Action>> {
        let mut slots: Vec<_> = self
            .book
            .entries(self.kind)
            .iter()
            .enumerate()
            .map(|(i, e)| Sector {
                title: e.name.clone(),
                mark: (i + 1).to_string(),
                action: Action::Copy(i),
            })
            .collect();
        let add = slots.len() < self.kind.limit();
        slots.push(Sector {
            title: if add { "Add preset" } else { self.kind.title() }.into(),
            mark: if add { "+" } else { "..." }.into(),
            action: if add {
                Action::New
            } else {
                Action::Open(self.kind)
            },
        });
        slots
    }

    pub fn key_available(&self, key: u8) -> bool {
        FUNCTION_KEYS.contains(&key)
            && self
                .book
                .with_key(key)
                .is_none_or(|(kind, i)| kind == self.kind && self.index == Some(i))
    }

    pub fn act(
        &mut self,
        action: Action,
        persist: impl FnOnce(&Presets) -> Result<(), String>,
    ) -> Result<(), String> {
        use Action::*;
        self.copied = None;
        self.error = None;
        let confirm = std::mem::take(&mut self.confirm);
        match action {
            Open(kind) => {
                self.kind = kind;
                self.cancel();
            }
            New if self.book.entries(self.kind).len() < self.kind.limit() => {
                self.index = None;
                self.draft = Some(Entry::default());
            }
            Edit(index) => {
                if let Some(entry) = self.book.entries(self.kind).get(index) {
                    self.index = Some(index);
                    self.draft = Some(entry.clone());
                }
            }
            Key(key) => {
                if key.is_some_and(|k| !self.key_available(k)) {
                    return Err("Shortcut already in use".into());
                }
                if let Some(draft) = &mut self.draft {
                    draft.key = key;
                }
            }
            Cancel => self.cancel(),
            Remove if !confirm => self.confirm = true,
            Toggle | Save | Remove | Move(_) => {
                let mut next = self.book.clone();
                let list = next.entries_mut(self.kind);
                match action {
                    Toggle => match self.kind {
                        Kind::Command => next.command_wheel = !next.command_wheel,
                        Kind::Stash => next.stash_wheel = !next.stash_wheel,
                    },
                    Save => {
                        let Some(draft) = self.draft.clone() else {
                            return Ok(());
                        };
                        if let Some(i) = self.index {
                            list[i] = draft;
                        } else {
                            list.push(draft);
                        }
                    }
                    Remove => {
                        let Some(i) = self.index else { return Ok(()) };
                        list.remove(i);
                    }
                    Move(delta) => {
                        let Some(i) = self.index else { return Ok(()) };
                        let j = i.saturating_add_signed(delta as isize);
                        if j >= list.len() || j == i {
                            return Ok(());
                        }
                        list.swap(i, j);
                    }
                    _ => unreachable!(),
                }
                next.validate()?;
                persist(&next)?;
                self.book = next;
                if let Move(delta) = action {
                    self.index = self.index.map(|i| i.saturating_add_signed(delta as isize));
                } else {
                    self.cancel();
                }
            }
            New | Copy(_) => {}
        }
        Ok(())
    }
    fn cancel(&mut self) {
        self.index = None;
        self.draft = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn failed_save_keeps_draft_and_last_working_wheel() {
        let mut editor =
            Editor::open(&Default::default(), &Presets::default(), Kind::Stash).unwrap();
        let ok = |_: &Presets| Ok(());
        editor.act(Action::New, ok).unwrap();
        *editor.field(Field::Name).unwrap() = "Gold".into();
        *editor.field(Field::Text).unwrap() = "gold|ring".into();
        editor.act(Action::Key(Some(5)), ok).unwrap();
        assert!(editor.act(Action::Save, |_| Err("full".into())).is_err());
        assert!(editor.book.stash.is_empty());
        editor.act(Action::Save, ok).unwrap();
        assert_eq!(editor.sectors()[0].action, Action::Copy(0));
        editor.act(Action::Open(Kind::Command), ok).unwrap();
        assert_eq!(editor.sectors()[0].action, Action::New);
        assert!(!editor.key_available(5));
        editor.act(Action::Open(Kind::Stash), ok).unwrap();
        editor.act(Action::Edit(0), ok).unwrap();
        assert!(editor.key_available(5));
        editor.act(Action::Remove, ok).unwrap();
        assert!(editor.confirm);
        editor.act(Action::Remove, ok).unwrap();
        assert!(editor.book.stash.is_empty());
    }
}
