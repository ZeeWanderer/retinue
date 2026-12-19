use crate::domain::offers::replies::{Group, LIMIT, Quick, Replies};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub(crate) enum Action {
    Open,
    Tab(Group),
    Edit(usize),
    Move(i8),
    Reset,
    Delete,
    Save,
    Back,
}

pub(crate) struct Draft {
    pub index: usize,
    pub text: String,
}

pub(crate) struct Editor {
    pub group: Group,
    pub draft: Option<Draft>,
    pub confirm: bool,
    pub error: Option<String>,
}

impl Default for Editor {
    fn default() -> Self {
        Self {
            group: Group::Quick,
            draft: None,
            confirm: false,
            error: None,
        }
    }
}

impl Editor {
    pub fn changed(&mut self) {
        self.confirm = false;
        self.error = None;
    }

    pub fn act(
        &mut self,
        action: Action,
        book: &mut Replies,
        persist: impl FnOnce(&Replies) -> Result<(), String>,
    ) -> Result<(), String> {
        let confirmed = self.confirm;
        self.changed();
        match action {
            Action::Open => {}
            Action::Tab(group) => {
                self.group = group;
                self.draft = None;
            }
            Action::Back => self.draft = None,
            Action::Edit(index) => {
                let rows = book.entries(self.group);
                let text = match rows.get(index) {
                    Some(s) => s.clone(),
                    None if self.group != Group::Quick && index == rows.len() && index < LIMIT => {
                        String::new()
                    }
                    _ => return Ok(()),
                };
                self.draft = Some(Draft { index, text });
            }
            Action::Reset if self.group == Group::Quick => {
                if let Some(d) = &mut self.draft {
                    d.text = Quick::ALL[d.index].original().into();
                }
            }
            Action::Reset => {}
            Action::Delete if !confirmed => self.confirm = true,
            Action::Save | Action::Delete | Action::Move(_) => {
                let Some(d) = self.draft.as_mut() else {
                    return Ok(());
                };
                let mut next = book.clone();
                let i = d.index;
                let mut moved = None;
                if action == Action::Save {
                    next.set(self.group, i, &d.text)?;
                } else if let Some(rows) = next.custom_mut(self.group).filter(|v| i < v.len()) {
                    if let Action::Move(delta) = action {
                        let j = i.saturating_add_signed(delta as isize);
                        if i == j || j >= rows.len() {
                            return Ok(());
                        }
                        rows.swap(i, j);
                        moved = Some(j);
                    } else {
                        rows.remove(i);
                    }
                } else {
                    return Ok(());
                }
                persist(&next)?;
                *book = next;
                if let Some(j) = moved {
                    d.index = j;
                } else {
                    self.draft = None;
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::preferences::Preferences;

    #[test]
    fn edits_survive_save_errors_and_only_persist_chosen_values() {
        let mut editor = Editor::default();
        let mut prefs = Preferences::default();
        let mut book = Replies::default();
        let mut run = |editor: &mut Editor, book: &mut Replies, what| {
            editor
                .act(what, book, |next| {
                    prefs.trade_replies = next.clone();
                    Ok(())
                })
                .unwrap()
        };
        run(&mut editor, &mut book, Action::Tab(Group::Incoming));
        for (index, message) in ["first", "second"].into_iter().enumerate() {
            run(&mut editor, &mut book, Action::Edit(index));
            editor.draft.as_mut().unwrap().text = message.into();
            run(&mut editor, &mut book, Action::Save);
        }
        run(&mut editor, &mut book, Action::Edit(1));
        editor.draft.as_mut().unwrap().text = "second (edit)".into();
        run(&mut editor, &mut book, Action::Move(-1));
        assert!(
            editor
                .act(Action::Save, &mut book, |_| Err("not writable".into()))
                .is_err()
        );
        assert_eq!(editor.draft.as_ref().unwrap().index, 0);
        assert_eq!(book.entries(Group::Incoming), ["second", "first"]);
        run(&mut editor, &mut book, Action::Save);
        run(&mut editor, &mut book, Action::Edit(1));
        run(&mut editor, &mut book, Action::Delete);
        assert!(editor.confirm);
        run(&mut editor, &mut book, Action::Delete);
        assert_eq!(book.entries(Group::Incoming), ["second (edit)"]);
        let p: Preferences = serde_json::from_slice(&serde_json::to_vec(&prefs).unwrap()).unwrap();
        assert_eq!(p.trade_replies, book);
    }

    #[test]
    fn invalid_templates_do_not_reset_other_preferences() {
        let p: Preferences = serde_json::from_value(serde_json::json!({
            "show_xp":true,
            "trade_replies":{"incoming":["one\ntwo"]}
        }))
        .unwrap();
        assert!(p.show_xp);
        assert_eq!(p.trade_replies, Replies::default());
        let mut book = Replies::default();
        for bad in ["", "  ", "one\rtwo", &"a".repeat(257)] {
            assert!(book.set(Group::Incoming, 0, bad).is_err());
        }
        assert!(book.set(Group::Incoming, 1, "no holes").is_err());
    }
}
