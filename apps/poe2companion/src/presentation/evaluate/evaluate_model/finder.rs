use super::*;
use retinue_client::reload::Gate;

impl MarketStat {
    pub fn source(&self) -> &str {
        self.id.split_once('.').map_or("", |(source, _)| source)
    }
}

#[derive(Default)]
pub struct Finder {
    pub catalog: Option<MarketCatalog>,
    pub exchange: Option<Exchange>,
    keys: Vec<String>,
    stat_keys: Vec<String>,
    pub stat_text: Option<String>,
    pub groups: StatGroups,
    pub text: String,
    pub min_price: String,
    pub max_price: String,
    pub ungrouped: bool,
    pub(super) matches: Vec<usize>,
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
    pub const PAGE: usize = 3;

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

    pub fn choosing(&self) -> bool {
        self.stat_text.is_some() || self.exchange.as_ref().is_some_and(|e| e.picker.is_some())
    }

    pub fn currency_suggestions(&self) -> impl Iterator<Item = (usize, &CatalogChoice)> {
        self.matches
            .iter()
            .enumerate()
            .skip(self.first)
            .take(Self::ROWS)
            .filter_map(|(row, &i)| Some((row, self.catalog.as_ref()?.currencies.get(i)?)))
    }

    pub fn pick_side(&mut self, side: Option<Side>) {
        if let Some(exchange) = &mut self.exchange {
            exchange.picker = side;
            self.text.clear();
            self.edited();
        }
    }

    pub fn stat_suggestions(&self) -> impl Iterator<Item = (usize, &MarketStat)> {
        self.matches
            .iter()
            .enumerate()
            .skip(self.first)
            .take(Self::ROWS)
            .filter_map(|(row, &i)| Some((row, self.catalog.as_ref()?.stats.get(i)?)))
    }

    pub fn open_stats(&mut self) -> bool {
        if self.selected().is_none()
            || self.groups.count() >= StatGroups::LIMIT
            || self.stat_keys.is_empty()
        {
            return false;
        }
        self.stat_text = Some(String::new());
        self.edited();
        true
    }

    pub fn close_stats(&mut self) {
        self.stat_text = None;
        self.reset_matches();
    }

    pub fn remove_stat(&mut self, index: usize) -> bool {
        let rows = &mut self.groups.current_mut().filters;
        if index >= rows.len() {
            return false;
        }
        rows.remove(index);
        if rows.is_empty() {
            if self.groups.len() > 1 {
                self.groups.remove();
            } else {
                self.groups = StatGroups::default();
            }
        } else {
            let last_page = (rows.len() - 1) / Self::PAGE;
            self.groups.page = self.groups.page.min(last_page);
        }
        true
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

    fn reset_matches(&mut self) {
        self.matches.clear();
        self.cursor = 0;
        self.first = 0;
    }

    pub fn edited(&mut self) {
        self.reset_matches();
        if let Some(exchange) = &self.exchange {
            let (Some(side), Some(catalog)) = (exchange.picker, &self.catalog) else {
                return;
            };
            let terms: Vec<_> = self.text.split_whitespace().map(key).collect();
            let (selected, other) = (exchange.side(side), exchange.side(side.opposite()));
            for (index, label) in self.keys.iter().enumerate() {
                if terms.iter().all(|t| label.contains(t))
                    && !other.contains(&catalog.currencies[index])
                {
                    self.matches.push(index);
                }
            }
            // Put prior selections within reach on open. Don't reorder while toggling.
            if terms.is_empty() {
                self.matches
                    .sort_by_key(|&i| !selected.contains(&catalog.currencies[i]));
            }
            return;
        }
        if let Some(query) = &self.stat_text {
            let Some(catalog) = &self.catalog else { return };
            let words: Vec<_> = query
                .split_whitespace()
                .map(key)
                .filter(|s| !s.is_empty())
                .collect();
            let group = self.groups.current();
            for (index, label) in self.stat_keys.iter().enumerate() {
                if words.iter().all(|term| label.contains(term))
                    && group.mode.accepts(&catalog.stats[index])
                    && !group
                        .filters
                        .iter()
                        .any(|f| f.stat.id == catalog.stats[index].id)
                {
                    self.matches.push(index);
                }
            }
            return;
        }
        self.selected = None;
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
        if self.stat_text.is_some() {
            let Some(stat) = self.catalog.as_ref().and_then(|c| c.stats.get(index)) else {
                return false;
            };
            let group = self.groups.current();
            if self.groups.count() >= StatGroups::LIMIT
                || !group.mode.accepts(stat)
                || group.filters.iter().any(|f| f.stat.id == stat.id)
            {
                return false;
            }
            self.groups.page = group.filters.len() / Self::PAGE;
            self.groups
                .current_mut()
                .filters
                .push(StatFilter::new(stat.clone()));
            self.close_stats();
            return true;
        }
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
        self.reset_matches();
    }

    fn index_stats(&mut self, stats: &mut [MarketStat]) {
        stats.sort_unstable_by(|a, b| {
            (a.source(), &a.text, &a.id).cmp(&(b.source(), &b.text, &b.id))
        });
        self.stat_keys = stats
            .iter()
            .map(|s| format!("{} {}", key(&s.text), s.source()))
            .collect();
    }

    pub(super) fn restore(
        &mut self,
        item: &MarketItem,
        max_price: &str,
        groups: &[StatGroup],
    ) -> Result<(), String> {
        let catalog = self.catalog.as_ref().ok_or("Catalog not available")?;
        let index = catalog
            .items
            .iter()
            .position(|candidate| candidate == item)
            .ok_or("Saved item is no longer in the trade catalog")?;
        self.groups.restore(groups, &catalog.stats)?;
        self.pick(index);
        self.max_price = max_price.to_owned();
        Ok(())
    }

    pub(super) fn query(&self, model: &EvaluateModel) -> Result<Value, String> {
        if self.stat_text.is_some() {
            return Err("Choose a stat or close the picker".into());
        }
        if !model.leagues().iter().any(|l| l.id == model.league) {
            return Err("Select a league".into());
        }
        if let Some(exchange) = &self.exchange {
            return exchange.query(model);
        }
        let item = self
            .selected()
            .ok_or("Choose an item or base from the list")?;
        let mut query = json!({"op":"market_search", "item":item, "league":model.league,
            "status":model.status, "currency":model.currency, "indexed":model.indexed,
            "sort_by":model.sort.key(), "sort":if model.descending {"desc"} else {"asc"}});
        if self.ungrouped {
            query["ungrouped"] = json!(true);
        }
        let min = parse_number(&self.min_price).map_err(|_| "Enter a valid minimum price")?;
        if let Some(price) = min {
            if price < 0. {
                return Err("Minimum price cannot be negative".into());
            }
            query["min_price"] = json!(price);
        }
        if let Some(max) =
            parse_number(&self.max_price).map_err(|_| "Enter a valid maximum price")?
        {
            if max <= 0.0 {
                return Err("Maximum price must be positive".into());
            }
            if min.is_some_and(|n| n > max) {
                return Err("Minimum price must not exceed maximum".into());
            }
            query["max_price"] = json!(max);
        }
        if let Some(rarity) = &model.rarity {
            if item.name.is_some()
                || !model
                    .options("rarity")
                    .iter()
                    .any(|o| o.id.as_ref() == Some(rarity))
            {
                return Err("Selected rarity is not available".into());
            }
            query["rarity"] = json!(rarity);
        }
        if !model.level.min.is_empty() || !model.level.max.is_empty() {
            query["item_level"] = model.level.range()?;
        }
        let groups = self.groups.query()?;
        if !groups.is_empty() {
            query["groups"] = Value::Array(groups);
        }
        Ok(query)
    }
}

impl EvaluateModel {
    pub fn can_add_stat(&self) -> bool {
        self.finder.as_ref().is_some_and(|f| {
            f.selected().is_some()
                && f.groups.count() < StatGroups::LIMIT
                && f.stat_text.is_none()
                && (!f.stat_keys.is_empty() || (!self.loading && self.retry_after() == 0))
        })
    }

    pub fn begin_market(&mut self, gate: &Gate) -> Result<u64, String> {
        let id = self
            .try_begin_copy(ItemAction::Evaluate, gate)
            .ok_or("Item capture in progress")?;
        self.copying = false;
        self.visible = true;
        self.loading = true;
        self.rarity = None;
        self.level.enabled = true;
        self.finder = Some(Box::default());
        Ok(id)
    }

    pub fn catalog(&self) -> Option<&MarketCatalog> {
        self.finder.as_ref()?.catalog.as_ref()
    }

    pub fn adding_listing(&self) -> bool {
        self.pending_listing_stats.is_some()
    }

    /// Returns a catalog generation only when the selected stat IDs need a lazy lookup.
    pub fn add_listing_stats(&mut self, index: usize) -> Option<u64> {
        if self.loading || self.results_stale {
            return None;
        }
        let ids = &self.results.as_ref()?.listings.get(index)?.stat_ids;
        if ids.is_empty() || self.finder.as_ref()?.selected().is_none() {
            return None;
        }
        let ids = ids.clone();
        if self.catalog()?.stats.is_empty() {
            if self.retry_after() > 0 {
                self.error = Some("Trade requests are cooling down".into());
                return None;
            }
            self.generation = self.generation.wrapping_add(1);
            self.fetching = false;
            self.error = None;
            self.loading = true;
            self.pending_listing_stats = Some(ids);
            return Some(self.generation);
        }
        self.apply_listing_stats(&ids);
        None
    }

    fn apply_listing_stats(&mut self, ids: &[String]) {
        let Some(finder) = self.finder.as_mut() else {
            return;
        };
        let Some(catalog) = &finder.catalog else {
            return;
        };
        match finder.groups.append_listing(ids, &catalog.stats) {
            Ok(()) => self.invalidate(),
            Err(e) => self.error = Some(e),
        }
    }

    pub fn catalog_loaded(&mut self, id: u64, mut catalog: MarketCatalog) -> bool {
        if id != self.generation {
            return false;
        }
        let Some(finder) = self.finder.as_mut() else {
            return false;
        };
        self.loading = false;
        if let Some(editor) = &mut finder.exchange {
            if catalog.currencies.is_empty() {
                self.error = Some("No exchange items available".into());
                return false;
            }
            editor.initialize(&catalog);
            finder.keys = catalog
                .currencies
                .iter()
                .map(|c| format!("{} {}", key(&c.text), key(&c.id)))
                .collect();
            finder.catalog = Some(catalog);
            self.update_league();
            return true;
        }
        finder.index_stats(&mut catalog.stats);
        // A lazy stat request must not reset the selected base, price or league.
        if let Some(existing) = finder.catalog.as_mut() {
            existing.stats = catalog.stats;
            if let Some(ids) = self.pending_listing_stats.take() {
                self.apply_listing_stats(&ids);
            } else if !finder.open_stats() {
                self.error = Some("No trade stats available".into());
            }
            return true;
        }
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
