use super::*;
use retinue_client::reload::Gate;

#[derive(Default)]
pub struct Finder {
    pub catalog: Option<MarketCatalog>,
    keys: Vec<String>,
    pub text: String,
    pub max_price: String,
    matches: Vec<usize>,
    pub cursor: usize,
    pub first: usize,
    selected: Option<usize>,
}

fn key(s: &str) -> String {
    s.chars()
        .filter(|c| c.is_alphanumeric())
        .flat_map(char::to_lowercase)
        .collect()
}

impl Finder {
    pub const ROWS: usize = 6;

    pub fn selected(&self) -> Option<&MarketItem> {
        self.catalog.as_ref()?.items.get(self.selected?)
    }

    pub fn suggestions(&self) -> impl Iterator<Item = (usize, &MarketItem)> {
        self.matches
            .iter()
            .enumerate()
            .skip(self.first)
            .take(Self::ROWS)
            .filter_map(|(i, &index)| Some((i, self.catalog.as_ref()?.items.get(index)?)))
    }

    pub fn row_count(&self) -> usize {
        if self.selected.is_none() && !self.text.trim().is_empty() {
            self.matches.len().clamp(1, Self::ROWS)
        } else {
            0
        }
    }

    pub fn last_start(&self) -> usize {
        self.matches.len().saturating_sub(Self::ROWS)
    }

    pub fn edited(&mut self) {
        self.selected = None;
        self.matches.clear();
        self.cursor = 0;
        self.first = 0;
        let needle = key(&self.text);
        if needle.is_empty() {
            return;
        }
        // Stable catalog order within each rank. Match unique names separately
        // so typing a base doesn't bury it under all of its unique variants.
        for rank in 0..3 {
            self.matches
                .extend(self.keys.iter().enumerate().filter_map(|(i, label)| {
                    let matches = match rank {
                        0 => label == &needle,
                        1 => label.len() != needle.len() && label.starts_with(&needle),
                        _ => !label.starts_with(&needle) && label.contains(&needle),
                    };
                    matches.then_some(i)
                }));
        }
    }

    pub fn step(&mut self, delta: isize) {
        self.cursor = self
            .cursor
            .saturating_add_signed(delta)
            .min(self.matches.len().saturating_sub(1));
        self.first = self
            .first
            .clamp(self.cursor.saturating_sub(Self::ROWS - 1), self.cursor);
    }

    pub fn select(&mut self, row: usize) -> bool {
        let Some(&index) = self.matches.get(row) else {
            return false;
        };
        self.pick(index);
        true
    }

    fn pick(&mut self, index: usize) {
        let Some(item) = self.catalog.as_ref().and_then(|c| c.items.get(index)) else {
            return;
        };
        self.text
            .clone_from(item.name.as_ref().unwrap_or(&item.base));
        self.selected = Some(index);
        self.matches.clear();
        self.cursor = 0;
        self.first = 0;
    }

    pub(super) fn restore(&mut self, item: &MarketItem, max_price: &str) -> Result<(), String> {
        let index = self
            .catalog
            .as_ref()
            .and_then(|c| c.items.iter().position(|candidate| candidate == item))
            .ok_or("Saved item is no longer in the trade catalog")?;
        self.pick(index);
        self.max_price = max_price.to_owned();
        Ok(())
    }

    pub(super) fn query(&self, model: &EvaluateModel) -> Result<Value, String> {
        let item = self
            .selected()
            .ok_or("Choose an item or base from the list")?;
        if !model.leagues().iter().any(|l| l.id == model.league) {
            return Err("Select a league".into());
        }
        let mut query = json!({"op":"market_search", "item":item, "league":model.league,
            "status":model.status, "currency":model.currency, "indexed":model.indexed,
            "sort_by":model.sort.key(), "sort":if model.descending {"desc"} else {"asc"}});
        if let Some(max) =
            parse_number(&self.max_price).map_err(|_| "Enter a valid maximum price")?
        {
            if max <= 0.0 {
                return Err("Maximum price must be positive".into());
            }
            query["max_price"] = json!(max);
        }
        Ok(query)
    }
}

impl EvaluateModel {
    pub fn begin_market(&mut self, gate: &Gate) -> Result<u64, String> {
        let id = self
            .try_begin_copy(ItemAction::Evaluate, gate)
            .ok_or("Item capture in progress")?;
        self.copying = false;
        self.visible = true;
        self.loading = true;
        self.finder = Some(Box::default());
        Ok(id)
    }

    pub fn catalog(&self) -> Option<&MarketCatalog> {
        self.finder.as_ref()?.catalog.as_ref()
    }

    pub fn catalog_loaded(&mut self, id: u64, catalog: MarketCatalog) -> bool {
        if id != self.generation {
            return false;
        }
        let Some(finder) = self.finder.as_mut() else {
            return false;
        };
        self.loading = false;
        finder.keys = catalog
            .items
            .iter()
            .map(|item| key(item.name.as_ref().unwrap_or(&item.base)))
            .collect();
        finder.catalog = Some(catalog);
        finder.edited();
        for (name, current) in [
            ("currency", &mut self.currency),
            ("indexed", &mut self.indexed),
        ] {
            if let Some(options) = finder
                .catalog
                .as_ref()
                .and_then(|c| c.search_options.get(name))
                && !options.iter().any(|o| o.id == *current)
            {
                *current = options.first().and_then(|o| o.id.clone());
            }
        }
        self.update_league();
        if !self
            .options("status")
            .iter()
            .any(|o| o.id.as_deref() == Some(self.status.as_str()))
        {
            self.status = self
                .options("status")
                .iter()
                .filter_map(|o| o.id.clone())
                .next()
                .unwrap_or_default();
        }
        true
    }
}
