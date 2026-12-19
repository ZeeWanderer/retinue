use super::{Folder, LIMIT, Library, Market, SavedSearch, valid_text, validate_folder};
use crate::data::{evaluation::MarketCatalog, market_link::SharedEntry};
use serde_json::{Value, json};

pub struct ImportPreview {
    pub name: String,
    pub folders: usize,
    pub favorites: usize,
    next: Library,
    selected: Folder,
}

impl Library {
    pub(super) fn validate_tree(&self) -> Result<(), String> {
        if self
            .parents
            .keys()
            .chain(self.colors.keys())
            .any(|key| !self.folders.contains(key))
        {
            return Err("Missing folder".into());
        }
        for folder in &self.folders {
            let mut key = folder;
            let mut depth = 1;
            while let Some(parent) = self.parents.get(key) {
                depth += 1;
                if depth > 64 || !self.folders.contains(parent) {
                    return Err("Invalid folder tree".into());
                }
                key = parent;
            }
        }
        Ok(())
    }

    pub fn path_label(&self, folder: Folder) -> String {
        let mut parts = vec![self.label(folder)];
        while let Some(parent) = self.parents.get(*parts.last().unwrap()) {
            parts.push(parent);
        }
        parts.reverse();
        parts.join(" / ")
    }

    // Child folders become siblings of a removed folder; their searches stay filed.
    pub(super) fn change_parent_links(&mut self, index: usize, new: Option<&str>) {
        let old = &self.folders[index];
        let parent = self.parents.remove(old);
        let color = self.colors.remove(old);
        self.parents.retain(|_, key| {
            if key != old {
                return true;
            }
            if let Some(replace) = new.or(parent.as_deref()) {
                *key = replace.into();
                true
            } else {
                false
            }
        });
        if let Some(name) = new {
            if let Some(parent) = parent {
                self.parents.insert(name.into(), parent);
            }
            if let Some(color) = color {
                self.colors.insert(name.into(), color);
            }
        }
    }

    fn collect_folder(
        &self,
        name: &str,
        parent: Option<usize>,
        rows: &mut Vec<Value>,
    ) -> Result<(), String> {
        let index = rows.len();
        let mut row = json!({"name":name});
        if let Some(c) = self.colors.get(name) {
            row["color"] = json!(c);
        }
        if let Some(parent) = parent {
            row["parent"] = json!(parent);
        }
        rows.push(row);
        for entry in self
            .entries
            .iter()
            .filter(|e| e.folder.as_deref() == Some(name))
        {
            let mut favorite = entry.share()?;
            favorite["parent"] = json!(index);
            rows.push(favorite);
        }
        for child in &self.folders {
            if self.parents.get(child).map(String::as_str) == Some(name) {
                self.collect_folder(child, Some(index), rows)?;
            }
        }
        Ok(())
    }

    fn new_folder_name(&self, name: &str) -> Result<String, String> {
        if self.folders.len() >= LIMIT {
            return Err("Folder limit reached".into());
        }
        if validate_folder(name, &self.folders, None).is_ok() {
            return Ok(name.into());
        }
        for n in 2..=LIMIT + 2 {
            let candidate = format!(
                "{} ({n})",
                name.chars().take(58).collect::<String>().trim_end()
            );
            if validate_folder(&candidate, &self.folders, None).is_ok() {
                return Ok(candidate);
            }
        }
        Err("Too many matching folders".into())
    }
}

impl Market {
    pub fn share_request(&self) -> Result<Value, String> {
        let mut rows = Vec::new();
        if let Some(index) = self.editing {
            rows.push(
                self.library
                    .entries
                    .get(index)
                    .ok_or("No favorite selected")?
                    .share()?,
            );
        } else {
            let folder = self
                .picker
                .as_ref()
                .and_then(|p| p.editor.as_ref())
                .and_then(|e| e.index)
                .and_then(|i| self.library.folders.get(i))
                .ok_or("No folder selected")?;
            self.library.collect_folder(folder, None, &mut rows)?;
        }
        Ok(json!({"op":"market_share","entries":rows}))
    }

    pub fn preview_import(
        &mut self,
        catalog: MarketCatalog,
        rows: Vec<SharedEntry>,
    ) -> Result<(), String> {
        if self.unavailable {
            return Err("Cannot update market.json".into());
        }
        let mut next = self.library.clone();
        let mut selected = self.folder;
        let mut names: Vec<Option<String>> = Vec::with_capacity(rows.len());
        let mut favorites = Vec::new();
        let mut root = None;
        for (i, row) in rows.into_iter().enumerate() {
            if row.name.is_empty() || row.name.trim() != row.name || !valid_text(&row.name) {
                return Err("Invalid name in share code".into());
            }
            let parent = match (i, row.parent) {
                (0, None) => next.assignment(self.folder),
                (_, Some(id)) => Some(
                    names
                        .get(id)
                        .and_then(Option::as_ref)
                        .cloned()
                        .ok_or("Invalid parent folder")?,
                ),
                _ => return Err("Invalid share structure".into()),
            };
            if row.market.is_some() || row.exchange.is_some() {
                if next.entries.len() + favorites.len() >= LIMIT {
                    return Err("Saved search limit reached".into());
                }
                let mut saved = SavedSearch::from_shared(row, &catalog)?;
                saved.folder = parent;
                root.get_or_insert_with(|| saved.name.clone());
                favorites.push(saved);
                names.push(None);
            } else {
                let name = next.new_folder_name(&row.name)?;
                if let Some(p) = parent {
                    next.parents.insert(name.clone(), p);
                }
                if let Some(color) = row.color {
                    next.colors.insert(name.clone(), color);
                }
                if i == 0 {
                    selected = Folder::Named(next.folders.len());
                    root = Some(name.clone());
                }
                next.folders.push(name.clone());
                names.push(Some(name));
            }
        }
        let name = root.ok_or("Empty share code")?;
        let count = favorites.len();
        next.entries.splice(0..0, favorites);
        next.validate()?;
        let preview = ImportPreview {
            name,
            folders: next.folders.len() - self.library.folders.len(),
            favorites: count,
            next,
            selected,
        };
        self.links.as_mut().ok_or("Import closed")?.preview = Some(Box::new(preview));
        Ok(())
    }

    pub(super) fn accept_import(&mut self) -> Result<(), String> {
        let preview = self
            .links
            .as_ref()
            .and_then(|l| l.preview.as_ref())
            .ok_or("Preview a code first")?;
        let selected = preview.selected;
        self.save(preview.next.clone())?;
        self.links = None;
        self.choose(selected);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::presentation::evaluate::market::{Action, EvaluateModel};
    fn catalog() -> MarketCatalog {
        serde_json::from_value(
            json!({"items":[{"base":"Gold Ring"}],"search_options":{"status":[
            {"id":"securable","text":"Instant"}]},"league":"A","leagues":[{"id":"A","text":"A"}]}),
        )
        .unwrap()
    }
    fn entries() -> Vec<SharedEntry> {
        serde_json::from_value(json!([{"name":"Gear","color":"cyan"},{"name":"Rings","parent":0},
            {"name":"Life","parent":1,"color":"deep-orange","sort_by":"ilvl","sort":"desc",
                "market":{"item":{"base":"Gold Ring"},"status":"securable","min_price":1.25,"ungrouped":true,"groups":[]}}])).unwrap()
    }

    #[test]
    fn nested_share_previews_then_saves_once_and_replays_in_selected_folder() {
        let gate = Default::default();
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("market.json");
        let mut market = Market::empty(&gate, path.clone()).unwrap();
        let mut model = EvaluateModel::default();
        market.library.folders.push("Gear".into());
        market.folder = Folder::Named(0);
        market.act(Action::Links, &model).unwrap();
        market.preview_import(catalog(), entries()).unwrap();
        assert_eq!(
            market
                .links
                .as_ref()
                .unwrap()
                .preview
                .as_ref()
                .unwrap()
                .name,
            "Gear (2)"
        );
        assert_eq!(market.library.folders.len(), 1);
        assert!(market.back());
        assert!(!path.exists());
        market.act(Action::Links, &model).unwrap();
        market.preview_import(catalog(), entries()).unwrap();
        market.act(Action::AcceptImport, &model).unwrap();
        assert_eq!(market.folder, Folder::Named(1));
        let mut reopened = Market::open_at(&gate, path).unwrap();
        assert_eq!(
            reopened.library.path_label(Folder::Named(2)),
            "Gear / Gear (2) / Rings"
        );
        reopened.act(Action::Folders, &model).unwrap();
        reopened.act(Action::EditFolder(1), &model).unwrap();
        let export = reopened.share_request().unwrap();
        assert_eq!(export["entries"][0]["color"], "cyan");
        let row = &export["entries"][2];
        assert_eq!(row["parent"], 1);
        assert_eq!(row["sort_by"], "ilvl");
        assert_eq!(row["color"], "deep-orange");
        assert_eq!(row["market"]["min_price"], 1.25);
        let pending = model
            .begin_saved(reopened.library.entries[0].clone(), &gate)
            .unwrap();
        assert!(model.catalog_loaded(pending, catalog()));
        assert_eq!(model.apply_pending_search(), Ok(true));
        let query = model.search().unwrap();
        assert_eq!(query["sort"], "desc");
        assert_eq!(query["ungrouped"], true);
        *reopened.edit_name().unwrap() = "Armour".into();
        reopened.act(Action::SaveFolder, &model).unwrap();
        assert_eq!(
            reopened.library.path_label(Folder::Named(2)),
            "Gear / Armour / Rings"
        );
    }

    #[test]
    fn corrupt_folder_or_stale_stat_is_never_partly_inserted() {
        let gate = Default::default();
        let mut market = Market::empty(&gate, Default::default()).unwrap();
        market
            .act(Action::Links, &EvaluateModel::default())
            .unwrap();
        let mut bad = entries();
        bad[1].parent = Some(1);
        assert!(market.preview_import(catalog(), bad).is_err());
        let mut stale = entries();
        stale[2].market.as_mut().unwrap().groups = serde_json::from_value(json!([
            {"mode":"and","filters":[{"id":"removed","disabled":false}]}]))
        .unwrap();
        assert!(market.preview_import(catalog(), stale).is_err());
        assert!(market.library.folders.is_empty());
        assert!(market.links.as_ref().unwrap().preview.is_none());
    }
}
