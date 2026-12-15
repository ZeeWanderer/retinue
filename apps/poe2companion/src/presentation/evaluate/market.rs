use super::evaluate_model::{EvaluateModel, saved::SavedSearch};
use crate::domain::preferences::save_json;
use retinue_client::{
    paths::{Base, Game, Paths},
    reload::{Gate, Interaction},
};
use std::path::PathBuf;

pub const PAGE: usize = 6;
const LIMIT: usize = 128;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Action {
    NewSearch,
    SaveCurrent,
    Run(usize),
    Edit(usize),
    Rename,
    Replace,
    Delete,
    Back,
    Previous,
    Next,
}

pub struct Market {
    _hold: Interaction,
    path: PathBuf,
    pub entries: Vec<SavedSearch>,
    pub position: Option<(u32, u32)>,
    pub first: usize,
    pub editing: Option<usize>,
    pub name: String,
    pub confirm: Option<Action>,
    pub error: Option<String>,
    pub unavailable: bool,
}

pub fn valid_text(text: &str) -> bool {
    text.chars().count() <= 64 && !text.chars().any(char::is_control)
}

impl Market {
    pub fn open(gate: &Gate) -> Option<Self> {
        let path = Paths::from_env()
            .game_directory(Base::Config, Game::Poe2)
            .join("companion/market.json");
        let mut market = Self::empty(gate, path)?;
        if market.load().is_err() {
            market.unavailable = true;
            market.error = Some("Cannot read market.json. Your file was not changed.".into());
        }
        Some(market)
    }

    pub fn empty(gate: &Gate, path: PathBuf) -> Option<Self> {
        Some(Self {
            _hold: gate.try_interaction()?,
            path,
            entries: Vec::new(),
            position: None,
            first: 0,
            editing: None,
            name: String::new(),
            confirm: None,
            error: None,
            unavailable: false,
        })
    }

    fn load(&mut self) -> Result<(), String> {
        let file = match std::fs::File::open(&self.path) {
            Ok(file) => file,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(()),
            Err(error) => return Err(error.to_string()),
        };
        let entries: Vec<SavedSearch> =
            serde_json::from_reader(std::io::BufReader::new(file)).map_err(|e| e.to_string())?;
        if entries.len() > LIMIT || entries.iter().any(|v| !valid_text(&v.name)) {
            return Err("Invalid saved searches".into());
        }
        self.entries = entries;
        Ok(())
    }

    pub fn back(&mut self) -> bool {
        if self.confirm.take().is_some() {
            return true;
        }
        if self.editing.take().is_some() {
            self.error = None;
            return true;
        }
        false
    }

    pub fn act(
        &mut self,
        action: Action,
        model: &EvaluateModel,
    ) -> Result<Option<SavedSearch>, String> {
        if self.unavailable {
            return Ok(None);
        }
        self.error = None;
        let confirmed = self.confirm.take() == Some(action);
        match action {
            Action::NewSearch => return Ok(None),
            Action::Run(index) => return Ok(self.entries.get(index).cloned()),
            Action::Edit(index) => {
                if let Some(entry) = self.entries.get(index) {
                    self.name.clone_from(&entry.name);
                    self.editing = Some(index);
                }
            }
            Action::Back => self.editing = None,
            Action::Previous => self.first = self.first.saturating_sub(PAGE),
            Action::Next => self.first = (self.first + PAGE).min(self.last_page()),
            Action::Delete | Action::Replace if !confirmed => self.confirm = Some(action),
            Action::SaveCurrent | Action::Delete | Action::Replace | Action::Rename => {
                let mut next = self.entries.clone();
                if action == Action::SaveCurrent {
                    if next.len() >= LIMIT {
                        return Err(format!("Remove a search first (limit {LIMIT})"));
                    }
                    let mut saved = SavedSearch::capture(model)?;
                    let original = saved.name.clone();
                    let mut suffix = 2;
                    while next.iter().any(|entry| entry.name == saved.name) {
                        saved.name = format!(
                            "{} ({suffix})",
                            original.chars().take(58).collect::<String>()
                        );
                        suffix += 1;
                    }
                    next.insert(0, saved);
                } else {
                    let index = self
                        .editing
                        .filter(|&i| i < next.len())
                        .ok_or("No search selected")?;
                    if action == Action::Delete {
                        next.remove(index);
                    } else {
                        let name = self.name.trim();
                        if name.is_empty() || !valid_text(name) {
                            return Err("Enter a name of up to 64 characters".into());
                        }
                        if action == Action::Replace {
                            next[index] = SavedSearch::capture(model)?;
                        }
                        next[index].name = name.into();
                    }
                }
                save_json(self.path.clone(), &next).map_err(|_| "Could not save market.json")?;
                self.entries = next;
                self.first = if action == Action::SaveCurrent {
                    0
                } else {
                    self.first.min(self.last_page())
                };
                self.editing = None;
            }
        }
        Ok(None)
    }

    fn last_page(&self) -> usize {
        self.entries.len().saturating_sub(1) / PAGE * PAGE
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn saved_searches_reload_rename_replace_and_require_confirmed_deletion() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let gate = Gate::default();
        let data: serde_json::Value = serde_json::from_str(include_str!(
            "../../../tests/fixtures/evaluate-reference.json"
        ))
        .unwrap();
        let mut model = EvaluateModel::new(String::new());
        model.evaluated(
            0,
            serde_json::from_value(data["evaluation"].clone()).unwrap(),
        );
        model.visible = true;
        model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------".into();
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.act(Action::SaveCurrent, &model).unwrap();
        market.act(Action::Edit(0), &model).unwrap();
        market.name = "  Life ring  ".into();
        market.act(Action::Rename, &model).unwrap();
        let summary = market.entries[0].summary();
        model.filters[1].enabled = true;
        market.act(Action::Edit(0), &model).unwrap();
        market.act(Action::Replace, &model).unwrap();
        assert_eq!(market.entries[0].summary(), summary);
        market.act(Action::Replace, &model).unwrap();
        drop(market);
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.load().unwrap();
        assert_eq!(market.entries[0].name, "Life ring");
        assert_ne!(market.entries[0].summary(), summary);
        model.dismiss();
        assert!(market.act(Action::SaveCurrent, &model).is_err());
        market.act(Action::Edit(0), &model).unwrap();
        market.act(Action::Delete, &model).unwrap();
        assert_eq!(market.entries.len(), 1);
        assert!(market.back());
        market.act(Action::Delete, &model).unwrap();
        assert_eq!(market.entries.len(), 1);
        market.act(Action::Delete, &model).unwrap();
        assert!(market.entries.is_empty());
        market.load().unwrap();
        assert!(market.entries.is_empty());
        std::fs::write(&path, b"{").unwrap();
        assert!(market.load().is_err());
        assert_eq!(std::fs::read(path).unwrap(), b"{");
    }
}
