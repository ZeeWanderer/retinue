mod sharing;

use super::evaluate_model::{EvaluateModel, saved::SavedSearch};
use crate::domain::preferences::save_json;
use retinue_client::{
    paths::{Base, Game, Paths},
    reload::{Gate, Interaction},
};
use serde::{Deserialize, Serialize};
use std::{collections::BTreeMap, path::PathBuf};

pub const PAGE: usize = 6;
const LIMIT: usize = 128;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Folder {
    All,
    Unfiled,
    Named(usize),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Action {
    NewSearch,
    Exchange,
    Links,
    ImportLink,
    ExportLink,
    CopyLink,
    Share,
    AcceptImport,
    SaveCurrent,
    Run(usize),
    Live(usize),
    Alerts,
    Edit(usize),
    Save,
    Replace,
    Delete,
    Folders,
    Choose(Folder),
    NewFolder,
    EditFolder(usize),
    SaveFolder,
    RemoveFolder,
    Back,
    Previous,
    Next,
}

#[derive(Clone, Default, Serialize, Deserialize)]
pub struct Library {
    pub folders: Vec<String>,
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    parents: BTreeMap<String, String>,
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub colors: BTreeMap<String, String>,
    pub entries: Vec<SavedSearch>,
}

impl Library {
    fn validate(&self) -> Result<(), String> {
        if self.folders.len() > LIMIT || self.entries.len() > LIMIT {
            return Err("Too many folders or searches".into());
        }
        for (i, name) in self.folders.iter().enumerate() {
            validate_folder(name, &self.folders[..i], None)?;
        }
        self.validate_tree()?;
        if self.entries.iter().any(|entry| {
            !valid_text(&entry.name)
                || entry
                    .folder
                    .as_ref()
                    .is_some_and(|f| !self.folders.contains(f))
        }) {
            return Err("Invalid saved searches".into());
        }
        Ok(())
    }

    pub fn label(&self, folder: Folder) -> &str {
        match folder {
            Folder::All => "All searches",
            Folder::Unfiled => "Unfiled",
            Folder::Named(i) => &self.folders[i],
        }
    }

    fn assignment(&self, folder: Folder) -> Option<String> {
        match folder {
            Folder::Named(i) => Some(self.folders[i].clone()),
            Folder::All | Folder::Unfiled => None,
        }
    }

    // Keep the backing index: a filtered page is not a slice of the saved list.
    pub fn searches(&self, folder: Folder) -> impl Iterator<Item = (usize, &SavedSearch)> {
        self.entries
            .iter()
            .enumerate()
            .filter(move |(_, entry)| match folder {
                Folder::All => true,
                Folder::Unfiled => entry.folder.is_none(),
                Folder::Named(i) => entry.folder.as_ref() == self.folders.get(i),
            })
    }
}

#[derive(Default)]
pub struct FolderPicker {
    pub first: usize,
    pub editor: Option<FolderEditor>,
}

pub struct FolderEditor {
    pub index: Option<usize>,
    pub name: String,
}

#[derive(Default)]
pub struct Links {
    pub input: String,
    pub sharing: bool,
    pub preview: Option<Box<sharing::ImportPreview>>,
    pub pending: Option<u64>,
    pub exported: Option<String>,
    pub copied: bool,
}

pub struct Market {
    _hold: Interaction,
    path: PathBuf,
    pub library: Library,
    pub folder: Folder,
    pub picker: Option<FolderPicker>,
    pub links: Option<Links>,
    pub position: Option<(u32, u32)>,
    pub first: usize,
    pub editing: Option<usize>,
    pub name: String,
    pub destination: Folder,
    pub confirm: Option<Action>,
    pub error: Option<String>,
    pub unavailable: bool,
}

pub fn valid_text(text: &str) -> bool {
    text.chars().count() <= 64 && !text.chars().any(char::is_control)
}

fn validate_folder(name: &str, folders: &[String], editing: Option<usize>) -> Result<(), String> {
    if name.is_empty() || name.trim() != name || !valid_text(name) {
        return Err("Enter a folder name of up to 64 characters".into());
    }
    let key = name.to_lowercase();
    if matches!(key.as_str(), "unfiled" | "all searches")
        || folders
            .iter()
            .enumerate()
            .any(|(i, f)| Some(i) != editing && f.to_lowercase() == key)
    {
        return Err("That folder name is already in use".into());
    }
    Ok(())
}

impl Market {
    pub fn open(gate: &Gate) -> Option<Self> {
        let path = Paths::from_env()
            .game_directory(Base::Config, Game::Poe2)
            .join("companion/market.json");
        Self::open_at(gate, path)
    }

    pub(super) fn open_at(gate: &Gate, path: PathBuf) -> Option<Self> {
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
            library: Library::default(),
            folder: Folder::All,
            picker: None,
            links: None,
            position: None,
            first: 0,
            editing: None,
            name: String::new(),
            destination: Folder::Unfiled,
            confirm: None,
            error: None,
            unavailable: false,
        })
    }

    fn load(&mut self) -> Result<(), String> {
        #[derive(Deserialize)]
        #[serde(untagged)]
        enum File {
            Grouped(Library),
            Flat(Vec<SavedSearch>),
        }

        let file = match std::fs::File::open(&self.path) {
            Ok(file) => file,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(()),
            Err(error) => return Err(error.to_string()),
        };
        let library = match serde_json::from_reader(std::io::BufReader::new(file))
            .map_err(|e| e.to_string())?
        {
            File::Grouped(library) => library,
            File::Flat(entries) => Library {
                entries,
                ..Default::default()
            },
        };
        library.validate()?;
        self.library = library;
        Ok(())
    }

    fn save(&mut self, next: Library) -> Result<(), String> {
        next.validate()?;
        let result = if next.folders.is_empty() {
            save_json(self.path.clone(), &next.entries)
        } else {
            save_json(self.path.clone(), &next)
        };
        result.map_err(|_| "Could not save market.json")?;
        self.library = next;
        Ok(())
    }

    pub fn name_action(&self) -> Option<Action> {
        if self.links.is_some() {
            return None;
        }
        match &self.picker {
            Some(picker) => picker.editor.as_ref().map(|_| Action::SaveFolder),
            None => self.editing.map(|_| Action::Save),
        }
    }

    pub fn edit_name(&mut self) -> Option<&mut String> {
        match &mut self.picker {
            Some(picker) => Some(&mut picker.editor.as_mut()?.name),
            None => self.editing.map(|_| &mut self.name),
        }
    }

    pub fn back(&mut self) -> bool {
        if self.links.take().is_some() {
            self.error = None;
            return true;
        }
        if self.confirm.take().is_some() {
            return true;
        }
        if let Some(picker) = &mut self.picker {
            if picker.editor.take().is_none() {
                self.picker = None;
            }
        } else if self.editing.take().is_none() {
            return false;
        }
        self.error = None;
        true
    }

    fn choose(&mut self, folder: Folder) {
        self.picker = None;
        if self.editing.is_some() {
            self.destination = folder;
        } else {
            self.folder = folder;
            self.first = 0;
        }
    }

    fn update_folder(&mut self, remove: bool) -> Result<(), String> {
        let editor = self
            .picker
            .as_ref()
            .and_then(|p| p.editor.as_ref())
            .ok_or("No folder selected")?;
        let name = editor.name.trim();
        let mut next = self.library.clone();
        if !remove {
            validate_folder(name, &next.folders, editor.index)?;
        }
        let selected = match editor.index {
            Some(i) => {
                let old = &next.folders[i];
                for entry in &mut next.entries {
                    if entry.folder.as_ref() == Some(old) {
                        entry.folder = (!remove).then(|| name.into());
                    }
                }
                next.change_parent_links(i, (!remove).then_some(name));
                if remove {
                    next.folders.remove(i);
                    Folder::Unfiled
                } else {
                    next.folders[i] = name.into();
                    Folder::Named(i)
                }
            }
            None => {
                if next.folders.len() >= LIMIT {
                    return Err(format!("Folder limit reached ({LIMIT})"));
                }
                next.folders.push(name.into());
                Folder::Named(next.folders.len() - 1)
            }
        };
        self.save(next)?;
        self.choose(selected);
        Ok(())
    }

    fn turn_page(&mut self, forward: bool) {
        let (first, count) = match self.picker.as_mut() {
            Some(picker) => (&mut picker.first, self.library.folders.len()),
            None => (&mut self.first, self.library.searches(self.folder).count()),
        };
        *first = if forward {
            (*first + PAGE).min(last_page(count))
        } else {
            first.saturating_sub(PAGE)
        };
    }

    pub fn act(
        &mut self,
        action: Action,
        model: &EvaluateModel,
    ) -> Result<Option<SavedSearch>, String> {
        if self.unavailable && !matches!(action, Action::Back | Action::Links) {
            return Ok(None);
        }
        self.error = None;
        let confirmed = self.confirm.take() == Some(action);
        match action {
            Action::NewSearch
            | Action::Alerts
            | Action::Exchange
            | Action::ImportLink
            | Action::ExportLink
            | Action::CopyLink => return Ok(None),
            Action::Links => self.links = Some(Links::default()),
            Action::Share => {
                self.links = Some(Links {
                    sharing: true,
                    ..Default::default()
                })
            }
            Action::AcceptImport => self.accept_import()?,
            Action::Back => {
                self.back();
            }
            Action::Run(index) => return Ok(self.library.entries.get(index).cloned()),
            Action::Live(index) => {
                return Ok(self
                    .library
                    .entries
                    .get(index)
                    .filter(|s| s.supports_live())
                    .cloned());
            }
            Action::Edit(index) => {
                if let Some(entry) = self.library.entries.get(index) {
                    self.name.clone_from(&entry.name);
                    self.editing = Some(index);
                    self.destination = entry
                        .folder
                        .as_ref()
                        .and_then(|name| self.library.folders.iter().position(|f| f == name))
                        .map_or(Folder::Unfiled, Folder::Named);
                }
            }
            Action::Folders => self.picker = Some(FolderPicker::default()),
            Action::Choose(Folder::Named(index)) if index >= self.library.folders.len() => {
                return Err("Folder no longer available".into());
            }
            Action::Choose(folder) => self.choose(folder),
            Action::NewFolder | Action::EditFolder(_) => {
                let index = match action {
                    Action::EditFolder(i) if self.editing.is_none() => Some(i),
                    Action::NewFolder => None,
                    _ => return Err("Finish editing the search first".into()),
                };
                let name = match index {
                    Some(i) => self
                        .library
                        .folders
                        .get(i)
                        .ok_or("No folder selected")?
                        .clone(),
                    None => String::new(),
                };
                let picker = self.picker.as_mut().ok_or("Open folders first")?;
                picker.editor = Some(FolderEditor { index, name });
            }
            Action::Previous | Action::Next => self.turn_page(action == Action::Next),
            Action::Delete | Action::Replace | Action::RemoveFolder if !confirmed => {
                self.confirm = Some(action);
            }
            Action::SaveFolder | Action::RemoveFolder => {
                self.update_folder(action == Action::RemoveFolder)?;
            }
            Action::SaveCurrent | Action::Delete | Action::Replace | Action::Save => {
                let mut next = self.library.clone();
                if action == Action::SaveCurrent {
                    if next.entries.len() >= LIMIT {
                        return Err(format!("Remove a search first (limit {LIMIT})"));
                    }
                    let mut saved = SavedSearch::capture(model)?;
                    saved.folder = next.assignment(self.folder);
                    let original = saved.name.clone();
                    let mut suffix = 2;
                    while next.entries.iter().any(|entry| entry.name == saved.name) {
                        saved.name = format!(
                            "{} ({suffix})",
                            original.chars().take(58).collect::<String>()
                        );
                        suffix += 1;
                    }
                    next.entries.insert(0, saved);
                } else {
                    let index = self
                        .editing
                        .filter(|&i| i < next.entries.len())
                        .ok_or("No search selected")?;
                    if action == Action::Delete {
                        next.entries.remove(index);
                    } else {
                        let name = self.name.trim();
                        if name.is_empty() || !valid_text(name) {
                            return Err("Enter a name of up to 64 characters".into());
                        }
                        if action == Action::Replace {
                            let mut replacement = SavedSearch::capture(model)?;
                            replacement.color = next.entries[index].color.take();
                            next.entries[index] = replacement;
                        }
                        next.entries[index].name = name.into();
                        next.entries[index].folder = next.assignment(self.destination);
                    }
                }
                self.save(next)?;
                self.first = if action == Action::SaveCurrent {
                    0
                } else {
                    self.first
                        .min(last_page(self.library.searches(self.folder).count()))
                };
                self.editing = None;
            }
        }
        Ok(None)
    }
}

fn last_page(count: usize) -> usize {
    count.saturating_sub(1) / PAGE * PAGE
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture() -> EvaluateModel {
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
        model
    }

    fn add_folder(market: &mut Market, model: &EvaluateModel, name: &str) {
        market.act(Action::Folders, model).unwrap();
        market.act(Action::NewFolder, model).unwrap();
        *market.edit_name().unwrap() = name.into();
        market.act(Action::SaveFolder, model).unwrap();
    }

    #[test]
    fn flat_favorites_survive_folder_creation_rename_replacement_and_removal() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let gate = Gate::default();
        let model = fixture();
        let original = SavedSearch::capture(&model).unwrap();
        let flat = serde_json::to_vec(&[original]).unwrap();
        std::fs::write(&path, &flat).unwrap();
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.load().unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), flat);
        market.act(Action::Edit(0), &model).unwrap();
        *market.edit_name().unwrap() = "My ring".into();
        add_folder(&mut market, &model, "  Rings  ");
        assert_eq!(market.name_action(), Some(Action::Save));
        assert_eq!(market.name, "My ring");
        assert_eq!(market.destination, Folder::Named(0));
        assert_eq!(market.folder, Folder::All);
        market.act(Action::Save, &model).unwrap();
        market.act(Action::Edit(0), &model).unwrap();
        market.act(Action::Replace, &model).unwrap();
        market.act(Action::Replace, &model).unwrap();
        assert_eq!(market.library.entries[0].folder.as_deref(), Some("Rings"));
        market.act(Action::Folders, &model).unwrap();
        market.act(Action::EditFolder(0), &model).unwrap();
        *market.edit_name().unwrap() = "Jewellery".into();
        market.act(Action::SaveFolder, &model).unwrap();
        market.act(Action::SaveCurrent, &model).unwrap();

        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.load().unwrap();
        assert_eq!(market.library.folders, ["Jewellery"]);
        assert_eq!(market.library.searches(Folder::Named(0)).count(), 2);
        assert_eq!(market.library.entries[1].name, "My ring");
        market.act(Action::Folders, &model).unwrap();
        market.act(Action::EditFolder(0), &model).unwrap();
        market.act(Action::RemoveFolder, &model).unwrap();
        assert_eq!(market.library.folders.len(), 1);
        assert!(market.back());
        assert_eq!(market.name_action(), Some(Action::SaveFolder));
        market.act(Action::RemoveFolder, &model).unwrap();
        market.act(Action::Back, &model).unwrap();
        assert_eq!(market.name_action(), None);
        assert_eq!(market.library.folders, ["Jewellery"]);
        market.act(Action::EditFolder(0), &model).unwrap();
        market.act(Action::RemoveFolder, &model).unwrap();
        market.act(Action::RemoveFolder, &model).unwrap();
        assert_eq!(market.folder, Folder::Unfiled);
        assert!(
            market
                .act(Action::Choose(Folder::Named(0)), &model)
                .is_err()
        );
        assert_eq!(market.folder, Folder::Unfiled);
        let restored: Vec<SavedSearch> =
            serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
        assert_eq!(restored.len(), 2);
        assert!(restored.iter().all(|entry| entry.folder.is_none()));
        assert_eq!(restored[1].name, "My ring");
    }

    #[test]
    fn filtered_pages_use_backing_indices_and_preserve_drafts_on_cancel() {
        let dir = tempfile::tempdir().unwrap();
        let gate = Gate::default();
        let model = fixture();
        let mut market = Market::empty(&gate, dir.path().join("market.json")).unwrap();
        add_folder(&mut market, &model, "Gear");
        for _ in 0..=PAGE {
            market.act(Action::SaveCurrent, &model).unwrap();
        }
        add_folder(&mut market, &model, "Other");
        market.act(Action::SaveCurrent, &model).unwrap();
        market.act(Action::Folders, &model).unwrap();
        market
            .act(Action::Choose(Folder::Named(0)), &model)
            .unwrap();
        market.act(Action::Next, &model).unwrap();
        let (index, entry) = market
            .library
            .searches(market.folder)
            .nth(market.first)
            .unwrap();
        assert_eq!(index, PAGE + 1);
        let name = entry.name.clone();
        assert_eq!(
            market
                .act(Action::Run(index), &model)
                .unwrap()
                .unwrap()
                .name,
            name
        );
        market.act(Action::Edit(index), &model).unwrap();
        market.act(Action::Folders, &model).unwrap();
        assert_eq!(market.name_action(), None);
        assert!(market.back());
        assert_eq!(market.name, name);
        assert_eq!(market.first, PAGE);
        market.act(Action::Folders, &model).unwrap();
        market.act(Action::Choose(Folder::Unfiled), &model).unwrap();
        market.act(Action::Save, &model).unwrap();
        assert_eq!(market.first, 0);
        assert_eq!(market.library.searches(market.folder).count(), PAGE);
        assert_eq!(market.library.entries[0].folder.as_deref(), Some("Other"));
        assert_eq!(market.library.entries[index].folder, None);
    }

    #[test]
    fn bad_folder_changes_leave_usable_library_and_file_intact() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let gate = Gate::default();
        let model = fixture();
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        add_folder(&mut market, &model, "Gear");
        let before = std::fs::read(&path).unwrap();
        market.act(Action::Folders, &model).unwrap();
        market.act(Action::NewFolder, &model).unwrap();
        for invalid in ["", "   ", "gEAR", "Unfiled", "All searches", "a\nb"] {
            *market.edit_name().unwrap() = invalid.into();
            assert!(market.act(Action::SaveFolder, &model).is_err());
        }
        market.path = path.join("invalid");
        *market.edit_name().unwrap() = "Rings".into();
        assert!(market.act(Action::SaveFolder, &model).is_err());
        assert_eq!(market.library.folders, ["Gear"]);
        assert_eq!(market.edit_name().unwrap(), "Rings");
        assert_eq!(std::fs::read(&path).unwrap(), before);

        let mut search = SavedSearch::capture(&model).unwrap();
        search.folder = Some("Missing".into());
        let orphan = Library {
            entries: vec![search],
            ..Default::default()
        };
        market.path = path.clone();
        let bad = serde_json::to_vec(&orphan).unwrap();
        std::fs::write(&path, &bad).unwrap();
        assert!(market.load().is_err());
        assert_eq!(market.library.folders, ["Gear"]);
        assert_eq!(std::fs::read(&path).unwrap(), bad);
    }

    #[test]
    fn saved_searches_reload_rename_replace_and_require_confirmed_deletion() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let gate = Gate::default();
        let mut model = fixture();
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.act(Action::SaveCurrent, &model).unwrap();
        market.act(Action::Edit(0), &model).unwrap();
        market.name = "  Life ring  ".into();
        market.act(Action::Save, &model).unwrap();
        let summary = market.library.entries[0].summary();
        model.filters[1].enabled = true;
        market.act(Action::Edit(0), &model).unwrap();
        market.act(Action::Replace, &model).unwrap();
        assert_eq!(market.library.entries[0].summary(), summary);
        market.act(Action::Replace, &model).unwrap();
        drop(market);
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        market.load().unwrap();
        assert_eq!(market.library.entries[0].name, "Life ring");
        assert_ne!(market.library.entries[0].summary(), summary);
        model.dismiss();
        assert!(market.act(Action::SaveCurrent, &model).is_err());
        market.act(Action::Edit(0), &model).unwrap();
        market.act(Action::Delete, &model).unwrap();
        assert_eq!(market.library.entries.len(), 1);
        assert!(market.back());
        market.act(Action::Delete, &model).unwrap();
        assert_eq!(market.library.entries.len(), 1);
        market.act(Action::Delete, &model).unwrap();
        assert!(market.library.entries.is_empty());
        market.load().unwrap();
        assert!(market.library.entries.is_empty());
        std::fs::write(&path, b"{").unwrap();
        assert!(market.load().is_err());
        assert_eq!(std::fs::read(path).unwrap(), b"{");
    }
}
