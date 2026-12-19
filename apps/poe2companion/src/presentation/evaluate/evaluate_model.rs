use crate::data::evaluation::*;
use crate::domain::budget::Budget;
use serde_json::{Value, json};

mod comparison;
mod exchange;
pub use exchange::{Exchange, Side};
mod finder;
mod links;
mod stat_groups;
pub use stat_groups::{GroupMode, StatGroups};
use stat_groups::{StatFilter, StatGroup};
pub(crate) mod saved;
pub use finder::Finder;
#[cfg(test)]
mod tests;

#[derive(Clone, Debug, Default, serde::Serialize, serde::Deserialize)]
pub struct Filter {
    pub enabled: bool,
    pub min: String,
    pub max: String,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum ItemAction {
    #[default]
    Evaluate,
    Inspect,
}

#[derive(Default)]
pub struct EvaluateModel {
    pub(crate) offers: crate::presentation::offers::Inbox,
    pub(crate) live: crate::presentation::live_search::Alerts,
    pub(crate) log: crate::presentation::client_log::Feed,
    item_interaction: Option<retinue_client::reload::Interaction>,
    pending_search: Option<Box<saved::SavedSearch>>,
    pending_listing_stats: Option<Vec<String>>,
    pub action: ItemAction,
    pub inspection: Option<std::sync::Arc<Inspection>>,
    pub waystone_warnings: crate::domain::preferences::Warnings,
    pub budget: Budget,
    pub visible: bool,
    pub generation: u64,
    pub copying: bool,
    pub loading: bool,
    pub text: String,
    pub evaluation: Option<std::sync::Arc<Evaluation>>,
    pub finder: Option<Box<Finder>>,
    pub filters: Vec<Filter>,
    pub show_hidden: bool,
    pub profile: Option<Profile>,
    pub(crate) profiles: crate::domain::preferences::profiles::Profiles,
    pub(crate) trade_language: crate::domain::trade_site::TradeLanguage,
    pub conditions: Vec<bool>,
    pub league: String,
    pub status: String,
    character: Option<String>,
    character_league: Option<String>,
    league_character: Option<String>,
    pub rarity: Option<String>,
    pub currency: Option<String>,
    pub quote: Option<String>,
    pub exchange_status: Option<String>,
    pub indexed: Option<String>,
    pub sort: ListingSort,
    pub descending: bool,
    pub level: Filter,
    pub base: bool,
    pub results: Option<Results>,
    comparison: comparison::Comparison,
    // New search IDs, kept separate from the visible table until there are rows to publish.
    replacement: Option<Results>,
    pub results_stale: bool,
    last_auto_attempt: Option<String>,
    pub error: Option<String>,
    pub fetching: bool,
    pub fetch_error: Option<String>,
    pub retry_at: Option<std::time::Instant>,
    cooldown_display: u64,
    pub prediction_generation: u64,
    pub predicting: bool,
    pub estimate: Option<Estimate>,
    pub expanded_estimate: bool,
    pub details_requested: bool,
    pub details_pending: bool,
}

#[derive(Default)]
pub struct Presentation {
    pub game_active: bool,
    pub keyboard: bool,
}

impl Presentation {
    pub fn visible(&self, model: &EvaluateModel) -> bool {
        model.visible && (self.game_active || self.keyboard)
    }

    pub fn blur(&mut self) {
        self.keyboard = false;
    }
}

impl EvaluateModel {
    #[cfg(test)]
    pub(super) fn edit_evaluation(&mut self) -> &mut Evaluation {
        std::sync::Arc::make_mut(self.evaluation.as_mut().unwrap())
    }

    pub fn currency_request(&self, scale: f32) -> crate::domain::currency::Request {
        let ids = self
            .results
            .iter()
            .flat_map(|r| r.listings.iter().map(|l| l.currency.clone()))
            .chain(self.estimate.iter().map(|e| e.currency.clone()))
            .chain(self.exchange_id().map(str::to_owned))
            .chain(
                self.exchange_editor()
                    .into_iter()
                    .flat_map(|editor| editor.side(Side::Want).iter().map(|c| c.id.clone())),
            );
        crate::domain::currency::Request::new(ids, (20.0 * scale).round() as u32, self.generation)
    }

    pub fn new(league: String) -> Self {
        Self {
            league,
            status: "securable".into(),
            base: true,
            ..Self::default()
        }
    }
    pub fn observe_session(&mut self, snapshot: &retinue_poe2::reader::Snapshot) -> bool {
        if let Some(player) = &snapshot.player {
            if self.character.as_deref() != Some(&player.name) {
                self.character = Some(player.name.clone());
                self.character_league = None;
            }
            if let Some(identity) = snapshot.social.as_ref().and_then(|s| s.local.as_ref())
                && identity.character == player.name
            {
                self.character_league = Some(identity.league.clone());
            }
        } else if matches!(snapshot.scene.as_str(), "login" | "select_character") {
            self.character = None;
            self.character_league = None;
            self.league_character = None;
        }
        let previous = self.league.clone();
        self.update_league();
        if self.league == previous {
            return false;
        }
        self.clear_prediction();
        self.invalidate();
        true
    }
    pub fn leagues(&self) -> &[League] {
        self.catalog()
            .map(|c| c.leagues.as_slice())
            .or_else(|| self.evaluation.as_ref().map(|e| e.leagues.as_slice()))
            .unwrap_or_default()
    }

    pub fn options(&self, key: &str) -> &[Choice] {
        self.catalog()
            .map(|c| &c.search_options)
            .or_else(|| self.evaluation.as_ref().map(|e| &e.search_options))
            .and_then(|opts| opts.get(key))
            .map(Vec::as_slice)
            .unwrap_or_default()
    }

    fn update_league(&mut self) {
        let Some(default) = self
            .catalog()
            .map(|c| &c.league)
            .or_else(|| self.evaluation.as_ref().map(|e| &e.league))
        else {
            return;
        };
        let available = |id: &str| self.leagues().iter().any(|l| l.id == id);
        if self.character != self.league_character
            && let Some(league) = &self.character_league
            && available(league)
        {
            self.league = league.clone();
            self.league_character = self.character.clone();
        } else if !available(&self.league) {
            self.league = default.clone();
        }
    }
    pub fn item(&self) -> Option<&Item> {
        match self.action {
            ItemAction::Inspect => self.inspection.as_ref().map(|i| &i.item),
            ItemAction::Evaluate => self.evaluation.as_ref().map(|e| &e.item),
        }
    }
    #[cfg(test)]
    pub fn copy(&mut self) -> u64 {
        self.begin_copy(ItemAction::Evaluate)
    }

    pub fn try_begin_copy(
        &mut self,
        action: ItemAction,
        gate: &retinue_client::reload::Gate,
    ) -> Option<u64> {
        if self.copying {
            return None;
        }
        if self.item_interaction.is_none() {
            self.item_interaction = Some(gate.try_interaction()?);
        }
        Some(self.begin_copy(action))
    }

    pub fn begin_copy(&mut self, action: ItemAction) -> u64 {
        self.show_hidden = false;
        self.finder = None;
        self.pending_search = None;
        self.clear_prediction();
        self.invalidate();
        self.action = action;
        self.inspection = None;
        self.visible = false;
        self.copying = true;
        self.evaluation = None;
        self.text.clear();
        self.filters.clear();
        self.profile = None;
        self.conditions.clear();
        self.level = Filter::default();
        self.sort = ListingSort::Price;
        self.descending = false;
        self.generation
    }
    pub fn sort_by(&mut self, column: ListingSort) {
        self.descending = self.sort != column || !self.descending;
        self.sort = column;
        if self.exchange_editor().is_some() {
            self.sort_offers();
        } else {
            self.refresh_results();
        }
    }
    pub fn invalidate(&mut self) {
        self.pending_listing_stats = None;
        self.generation = self.generation.wrapping_add(1);
        self.loading = false;
        self.error = None;
        self.results = None;
        self.comparison = Default::default();
        self.replacement = None;
        self.results_stale = false;
        self.fetching = false;
        self.fetch_error = None;
    }
    pub fn refresh_results(&mut self) {
        let results = self.results.take();
        self.invalidate();
        self.results_stale = results.is_some();
        self.results = results;
    }
    pub fn dismiss(&mut self) {
        self.finder = None;
        self.pending_search = None;
        self.clear_prediction();
        self.invalidate();
        self.copying = false;
        self.visible = false;
        self.item_interaction = None;
    }
    pub fn item_missed(&mut self, id: u64) -> bool {
        if id != self.generation || self.item().is_some() {
            return false;
        }
        if self.pending_search.is_some() {
            self.failed(id, "The saved item could not be recognized".into());
            return false;
        }
        self.dismiss();
        true
    }
    pub fn copied(&mut self, id: u64, text: String) -> bool {
        if id != self.generation {
            return false;
        }
        self.copying = false;
        self.visible = true;
        self.loading = true;
        self.text = text;
        true
    }
    pub fn inspected(&mut self, id: u64, inspection: Inspection) {
        if id == self.generation && self.action == ItemAction::Inspect {
            self.loading = false;
            self.error = None;
            self.inspection = Some(std::sync::Arc::new(inspection));
        }
    }
    pub fn evaluated(&mut self, id: u64, mut evaluation: Evaluation) {
        if id != self.generation || self.action != ItemAction::Evaluate {
            return;
        }
        self.loading = false;
        self.error = None;
        self.profile = None;
        self.show_hidden = self.profiles.show_hidden;
        if let Some(kind) = evaluation.item.profile_category {
            let item = &mut evaluation.item;
            item.profiles = self
                .profiles
                .applicable(kind)
                .filter(|profile| match profile {
                    Profile::Custom(id) => item.custom_profiles.iter().any(|selection| {
                        selection.id == *id && selection.rows.len() == item.modifiers.len()
                    }),
                    _ => true,
                })
                .collect();
            let default = self.profiles.defaults[kind as usize];
            item.default_profile = if item.profiles.contains(&default) {
                Some(default)
            } else {
                item.profiles.first().copied()
            };
        }
        if evaluation.item.exchange_id.is_some() {
            for (name, current) in [
                ("currency", &mut self.quote),
                ("status", &mut self.exchange_status),
            ] {
                if let Some(options) = evaluation.search_options.get(name)
                    && !options.iter().any(|o| o.id == *current)
                {
                    *current = options.first().and_then(|o| o.id.clone());
                }
            }
        } else if let Some(options) = evaluation.search_options.get("status")
            && !options
                .iter()
                .any(|o| o.id.as_deref() == Some(self.status.as_str()))
            && let Some(id) = options
                .iter()
                .find(|o| o.id.as_deref() == Some("securable"))
                .or_else(|| options.first())
                .and_then(|o| o.id.clone())
        {
            self.status = id;
        }
        self.filters = evaluation
            .item
            .modifiers
            .iter()
            .map(|m| Filter {
                min: m.ranges.allmods.min.map(number).unwrap_or_default(),
                max: m.ranges.allmods.max.map(number).unwrap_or_default(),
                enabled: m.selected && m.supported,
            })
            .collect();
        self.rarity = Some(evaluation.item.rarity.to_ascii_lowercase());
        self.conditions = evaluation
            .item
            .conditions
            .iter()
            .map(|c| c.id.is_some())
            .collect();
        self.level = Filter {
            min: evaluation
                .item
                .item_level
                .map(|v| v.to_string())
                .unwrap_or_default(),
            ..Filter::default()
        };
        self.base = evaluation.item.base_required || evaluation.item.category.is_none();
        let profile = evaluation.item.default_profile;
        self.evaluation = Some(evaluation.into());
        self.update_league();
        if let Some(profile) = profile {
            self.apply_profile(profile);
        }
    }
    pub fn apply_profile(&mut self, profile: Profile) {
        let Some(evaluation) = &self.evaluation else {
            return;
        };
        if !evaluation.item.profiles.contains(&profile) {
            return;
        }
        let custom = if let Profile::Custom(id) = profile {
            let Some(rule) = self.profiles.get(profile) else {
                return;
            };
            let Some(selection) = evaluation.item.custom_profiles.iter().find(|selection| {
                selection.id == id && selection.rows.len() == evaluation.item.modifiers.len()
            }) else {
                return;
            };
            Some((rule, selection))
        } else {
            None
        };
        for (i, (modifier, filter)) in evaluation
            .item
            .modifiers
            .iter()
            .zip(&mut self.filters)
            .enumerate()
        {
            let (range, enabled) = if let Some((rule, selection)) = custom {
                let row = &selection.rows[i];
                (
                    &row.bounds,
                    if rule.copy {
                        filter.enabled
                    } else {
                        row.enabled
                    },
                )
            } else {
                match profile {
                    Profile::Broad => (&modifier.ranges.fuzzy, filter.enabled),
                    Profile::Base => (&modifier.ranges.allmods, modifier.base_selected),
                    Profile::Quick => (&modifier.ranges.allmods, modifier.quick_selected),
                    Profile::Exact => (&modifier.ranges.allmods, modifier.exact_selected),
                    Profile::Custom(_) => unreachable!(),
                }
            };
            filter.min = range.min.map(number).unwrap_or_default();
            filter.max = range.max.map(number).unwrap_or_default();
            filter.enabled = modifier.supported && enabled;
        }
        self.base = profile == Profile::Base
            || evaluation.item.base_required
            || evaluation.item.category.is_none();
        self.level = Filter {
            min: evaluation
                .item
                .item_level
                .map(|v| v.to_string())
                .unwrap_or_default(),
            enabled: profile == Profile::Base && evaluation.item.item_level.is_some(),
            ..Filter::default()
        };
        self.profile = Some(profile);
    }
    pub fn searched(&mut self, id: u64, mut results: Results) {
        if id == self.generation {
            for (index, row) in results.listings.iter_mut().enumerate() {
                row.fetched_index = index;
            }
            self.loading = false;
            self.error = None;
            if results.listings.is_empty()
                && results.next_offset.is_some()
                && self
                    .results
                    .as_ref()
                    .is_some_and(|old| !old.listings.is_empty())
            {
                self.replacement = Some(results);
                self.results_stale = true;
            } else {
                self.results = Some(results);
                self.sort_offers();
                self.replacement = None;
                self.results_stale = false;
            }
            self.fetch_error = None;
            self.fetching = false;
        }
    }
    pub fn restore(&mut self) -> Option<Value> {
        if self.finder.is_some() {
            return None;
        }
        if self.loading {
            return None;
        }
        let mut request = self.query().ok()?;
        request["op"] = json!("trade_restore");
        self.generation = self.generation.wrapping_add(1);
        Some(request)
    }
    pub fn restored(&mut self, id: u64, reply: Restoration, requested: bool) -> bool {
        if id != self.generation || self.loading {
            return false;
        }
        if let Some(results) = reply.results {
            self.searched(id, results);
            return false;
        }
        let eligible = self.evaluation.as_ref().is_some_and(|e| {
            e.item.trade_unavailable.is_none() && (requested || e.item.auto_search)
        });
        if eligible && (requested || self.last_auto_attempt.as_ref() != Some(&self.text)) {
            self.last_auto_attempt = Some(self.text.clone());
            return reply.auto_search_allowed && self.retry_after() == 0;
        }
        false
    }
    pub fn fetch(&mut self, scroll: usize, visible: usize) -> Option<Value> {
        if self.loading
            || self.fetching
            || (self.results_stale && self.replacement.is_none())
            || self.retry_after() > 0
            || self.fetch_error.is_some()
        {
            return None;
        }
        let results = self.replacement.as_ref().or(self.results.as_ref())?;
        let offset = results.next_offset?;
        if scroll.saturating_add(visible) < results.listings.len().saturating_sub(2) {
            return None;
        }
        self.fetching = true;
        self.fetch_error = None;
        Some(json!({"op":"trade_fetch", "search_id":results.search_id, "offset":offset}))
    }
    pub fn fetched(&mut self, id: u64, page: ListingPage) {
        if id != self.generation || !self.fetching {
            return;
        }
        let Some(results) = self.replacement.as_mut().or(self.results.as_mut()) else {
            return;
        };
        if page.search_id != results.search_id || Some(page.offset) != results.next_offset {
            return;
        }
        let mut seen: std::collections::HashSet<_> =
            results.listings.iter().map(|row| row.id.clone()).collect();
        let start = results.listings.len();
        results.listings.extend(
            page.listings
                .into_iter()
                .filter(|row| seen.insert(row.id.clone()))
                .enumerate()
                .map(|(i, mut row)| {
                    row.fetched_index = start + i;
                    row
                }),
        );
        results.next_offset = page.next_offset;
        if (!results.listings.is_empty() || results.next_offset.is_none())
            && let Some(ready) = self.replacement.take()
        {
            self.results = Some(ready);
            self.results_stale = false;
        }
        self.fetching = false;
        self.fetch_error = None;
    }
    pub fn trade_url(&self) -> Option<&str> {
        self.replacement
            .as_ref()
            .or_else(|| self.results.as_ref().filter(|_| !self.results_stale))
            .map(|results| results.url.as_str())
    }
    pub fn retry_after(&self) -> u64 {
        self.retry_at
            .map(|at| {
                at.saturating_duration_since(std::time::Instant::now())
                    .as_secs_f64()
                    .ceil() as u64
            })
            .unwrap_or(0)
    }
    pub fn tick_cooldown(&mut self) -> bool {
        let seconds = self.retry_after();
        let changed = seconds != self.cooldown_display;
        self.cooldown_display = seconds;
        changed
    }
    pub fn cooldown_deadline(&self, now: std::time::Instant) -> Option<std::time::Instant> {
        self.retry_at
            .filter(|_| self.cooldown_display > 0)
            .map(|at| (at - std::time::Duration::from_secs(self.cooldown_display - 1)).max(now))
    }
    pub fn failed(&mut self, id: u64, error: String) {
        if id == self.generation {
            self.visible = true;
            self.copying = false;
            self.loading = false;
            if self.pending_listing_stats.take().is_none() && self.results.is_some() {
                self.fetch_error = Some(error);
            } else {
                self.error = Some(error);
            }
            self.fetching = false;
        }
    }
    pub fn clear_prediction(&mut self) {
        self.expanded_estimate = false;
        self.details_requested = false;
        self.details_pending = false;
        self.prediction_generation = self.prediction_generation.wrapping_add(1);
        self.predicting = false;
        self.estimate = None;
    }
    pub fn predict(&mut self) -> Option<(u64, Value)> {
        self.clear_prediction();
        if self.league.is_empty() || !self.evaluation.as_ref()?.prediction_available {
            return None;
        }
        let mut request = json!({"op":"trade_predict", "text":self.text, "league":self.league});
        if self.exchange_id().is_some() {
            request["exchange"] = true.into();
            request["currency"] = json!(self.quote);
        } else {
            self.predicting = true;
        }
        Some((self.prediction_generation, request))
    }
    pub fn exchange_id(&self) -> Option<&str> {
        self.evaluation.as_ref()?.item.exchange_id.as_deref()
    }
    pub fn exchange_quantity(&self) -> u32 {
        self.filters
            .first()
            .and_then(|f| f.min.parse::<u32>().ok())
            .filter(|&n| n > 0)
            .unwrap_or(1)
    }
    pub fn price_note(&self, index: usize) -> Option<String> {
        let listing = self.results.as_ref()?.listings.get(index)?;
        let (amount, lot) = (listing.amount, listing.lot?);
        if amount < 1. || lot < 1. || amount.fract() != 0. || lot.fract() != 0. {
            return None;
        }
        let (amount, lot) = (amount as u64, lot as u64);
        let (mut a, mut b) = (amount, lot);
        while b != 0 {
            (a, b) = (b, a % b);
        }
        Some(format!(
            "~price {}/{} {}",
            amount / a,
            lot / a,
            listing.currency
        ))
    }
    pub fn choose_variant(&mut self, index: usize) -> bool {
        let Some(evaluation) = &mut self.evaluation else {
            return false;
        };
        let Some(name) = evaluation.item.variants.get(index).cloned() else {
            return false;
        };
        std::sync::Arc::make_mut(evaluation).item.name = name;
        true
    }
    pub fn toggle_estimate(&mut self) -> Option<(u64, Value)> {
        if self.estimate.is_none() || self.exchange_id().is_some() {
            return None;
        }
        self.expanded_estimate = !self.expanded_estimate;
        if self.details_requested {
            return None;
        }
        self.details_requested = true;
        self.details_pending = true;
        self.prediction_generation = self.prediction_generation.wrapping_add(1);
        Some((
            self.prediction_generation,
            json!({"op":"trade_predict", "text":self.text,
            "league":self.league, "details":true}),
        ))
    }
    pub fn apply_suggestions(&mut self) -> bool {
        let (Some(e), Some(estimate)) = (&self.evaluation, &self.estimate) else {
            return false;
        };
        let mut changed = false;
        for (row, filter) in e.item.modifiers.iter().zip(&mut self.filters) {
            if row.supported
                && !filter.enabled
                && row
                    .id
                    .as_ref()
                    .is_some_and(|id| estimate.suggested_filters.contains(id))
            {
                filter.enabled = true;
                changed = true;
            }
        }
        changed
    }
    pub fn predicted(&mut self, id: u64, estimate: Option<Estimate>) {
        if id == self.prediction_generation {
            self.predicting = false;
            if self.details_pending {
                self.details_pending = false;
                if let (Some(current), Some(details)) = (&mut self.estimate, estimate) {
                    current.suggested_filters = details.suggested_filters;
                    current.lowering_filters = details.lowering_filters;
                }
            } else {
                self.estimate = estimate;
            }
        }
    }
    pub fn search(&mut self) -> Result<Value, String> {
        if self.loading {
            return Err("A request is already running".into());
        }
        if self.retry_after() > 0 {
            return Err("Trade requests are cooling down".into());
        }
        let mut request = self.query()?;
        request["refresh"] = json!(true);
        self.generation = self.generation.wrapping_add(1);
        self.loading = true;
        self.replacement = None;
        self.results_stale = self.results.is_some();
        self.error = None;
        self.fetching = false;
        self.fetch_error = None;
        Ok(request)
    }

    fn query(&self) -> Result<Value, String> {
        if let Some(finder) = &self.finder {
            return finder.query(self);
        }
        let evaluation = self.evaluation.as_ref().ok_or("No item to search")?;
        if evaluation.item.trade_unavailable.is_some() {
            return Err("This item is not listed in the trade catalog".into());
        }
        if !evaluation.leagues.iter().any(|l| l.id == self.league) {
            return Err("Choose your league before searching".into());
        }
        let mut filters = Vec::new();
        for (modifier, filter) in evaluation.item.modifiers.iter().zip(&self.filters) {
            if !filter.enabled {
                continue;
            }
            let id = modifier
                .id
                .as_ref()
                .filter(|_| modifier.supported)
                .ok_or("Unknown trade modifier")?;
            let min = parse_number(&filter.min)?;
            let max = parse_number(&filter.max)?;
            if id == "stock"
                && [min, max]
                    .into_iter()
                    .flatten()
                    .any(|v| v < 1. || v.fract() != 0.)
            {
                return Err("Stock must be a positive whole number".into());
            }
            if min.zip(max).is_some_and(|(min, max)| min > max) {
                return Err("Minimum must not exceed maximum".into());
            }
            let mut entry = json!({"id":id});
            if let Some(value) = min {
                entry["min"] = json!(value);
            }
            if let Some(value) = max {
                entry["max"] = json!(value);
            }
            filters.push(entry);
        }
        let mut request = json!({"op":"trade_search", "text":self.text, "league":self.league,
            "status":self.status, "currency":self.currency, "indexed":self.indexed,
            "sort":if self.descending { "desc" } else { "asc" },
            "base":self.base, "filters":filters});
        if self.exchange_id().is_some() {
            request["exchange"] = true.into();
            request["currency"] = json!(self.quote);
            request["status"] = json!(self.exchange_status);
            request.as_object_mut().unwrap().remove("indexed");
        }
        if self.sort != ListingSort::Price {
            request["sort_by"] = self.sort.key().into();
        }
        if !evaluation.item.variants.is_empty() {
            if evaluation.item.name.is_empty() {
                return Err("Select an item before searching".into());
            }
            request["variant"] = json!(evaluation.item.name);
        }
        request["conditions"] = json!(
            evaluation
                .item
                .conditions
                .iter()
                .zip(&self.conditions)
                .filter(|(_, enabled)| **enabled)
                .filter_map(|(c, _)| c.id.as_ref())
                .collect::<Vec<_>>()
        );
        if matches!(evaluation.item.rarity.as_str(), "Normal" | "Magic" | "Rare") {
            request["rarity"] = json!(self.rarity);
        }
        if self.level.enabled {
            request["item_level"] = self.level.range()?;
        }
        Ok(request)
    }

    pub fn choice_label(&self, key: &str) -> &str {
        if key == "league" {
            return self
                .leagues()
                .iter()
                .find(|l| l.id == self.league)
                .map(|l| l.text.as_str())
                .unwrap_or(&self.league);
        }
        let value = match key {
            "status" if self.exchange_id().is_some() || self.exchange_editor().is_some() => {
                self.exchange_status.as_deref()
            }
            "currency" if self.exchange_id().is_some() => self.quote.as_deref(),
            "status" => Some(self.status.as_str()),
            "rarity" => self.rarity.as_deref(),
            "currency" => self.currency.as_deref(),
            "indexed" => self.indexed.as_deref(),
            _ => None,
        };
        self.options(key)
            .iter()
            .find(|o| o.id.as_deref() == value)
            .map(|o| o.text.as_str())
            .unwrap_or(match key {
                "status" => "Instant Buyout",
                "currency" => "Exalted Orb Equivalent",
                "indexed" => "Any Time",
                "rarity" => value.unwrap_or("Any"),
                _ => "",
            })
    }
}

impl Filter {
    fn range(&self) -> Result<Value, String> {
        let mut range = json!({});
        for (key, text) in [("min", &self.min), ("max", &self.max)] {
            if let Some(value) = parse_number(text)? {
                if value.fract() != 0.0 || !(1.0..=100.0).contains(&value) {
                    return Err("Item level must be a whole number from 1 to 100".into());
                }
                range[key] = json!(value as u32);
            }
        }
        if range["min"]
            .as_u64()
            .zip(range["max"].as_u64())
            .is_some_and(|(a, b)| a > b)
        {
            return Err("Minimum must not exceed maximum".into());
        }
        Ok(range)
    }
}

pub fn numeric_edit(text: &str) -> bool {
    if text.len() > 16 {
        return false;
    }
    let text = text.strip_prefix(['+', '-']).unwrap_or(text);
    let mut decimal = false;
    text.chars()
        .all(|c| c.is_ascii_digit() || (c == '.' && !std::mem::replace(&mut decimal, true)))
}

pub fn parse_number(text: &str) -> Result<Option<f64>, String> {
    if text.trim().is_empty() {
        return Ok(None);
    }
    text.parse::<f64>()
        .ok()
        .filter(|v| v.is_finite() && v.abs() <= 1_000_000_000.0)
        .map(Some)
        .ok_or_else(|| "Enter a valid numeric range".into())
}

pub fn number(value: f64) -> String {
    format!("{value:.2}")
        .trim_end_matches('0')
        .trim_end_matches('.')
        .to_owned()
}
