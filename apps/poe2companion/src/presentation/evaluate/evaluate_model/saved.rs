use super::*;
use crate::domain::trade::validate_item_text;
use retinue_client::reload::Gate;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};

/// A favorite is the user's input, not a result ID, a listing or a raw HTTP request.
/// The trade catalog can change order and meaning between saving and running.
#[derive(Clone, Serialize, Deserialize)]
pub(crate) struct SavedSearch {
    pub name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub folder: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    #[serde(flatten)]
    criteria: Criteria,
    status: Option<String>,
    currency: Option<String>,
    indexed: Option<String>,
    sort: ListingSort,
    descending: bool,
}

// Keep the original flat Evaluate format readable without rewriting users' files.
#[derive(Clone, Serialize, Deserialize)]
#[serde(untagged)]
enum Criteria {
    Exchange {
        exchange: Exchange,
    },
    Market {
        item: MarketItem,
        #[serde(default)]
        min_price: String,
        #[serde(default)]
        ungrouped: bool,
        max_price: String,
        #[serde(default, skip_serializing_if = "Vec::is_empty")]
        stats: Vec<StatGroup>,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        rarity: Option<String>,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        item_level: Option<Filter>,
    },
    Evaluate(Box<EvaluateFilters>),
}

#[derive(Clone, Serialize, Deserialize)]
struct EvaluateFilters {
    pub base_type: String,
    text: String,
    category: Option<String>,
    exchange_id: Option<String>,
    variant: Option<String>,
    match_base: bool,
    rarity: Option<String>,
    profile: Option<Profile>,
    filters: BTreeMap<String, Filter>,
    conditions: BTreeSet<String>,
    level: Filter,
}

impl SavedSearch {
    pub fn supports_live(&self) -> bool {
        match &self.criteria {
            Criteria::Exchange { .. } => false,
            Criteria::Market { .. } => true,
            Criteria::Evaluate(filters) => filters.exchange_id.is_none(),
        }
    }

    pub fn capture(model: &EvaluateModel) -> Result<Self, String> {
        if model.visible
            && let Some(finder) = &model.finder
        {
            model.query()?;
            if let Some(exchange) = &finder.exchange {
                return Ok(Self {
                    name: exchange.summary().chars().take(64).collect(),
                    folder: None,
                    color: None,
                    criteria: Criteria::Exchange {
                        exchange: exchange.clone(),
                    },
                    status: model.exchange_status.clone(),
                    currency: None,
                    indexed: None,
                    sort: model.sort,
                    descending: model.descending,
                });
            }
            let item = finder.selected().ok_or("Select an item")?;
            return Ok(Self {
                folder: None,
                color: None,
                name: item
                    .name
                    .as_ref()
                    .unwrap_or(&item.base)
                    .chars()
                    .take(64)
                    .collect(),
                criteria: Criteria::Market {
                    item: item.clone(),
                    min_price: finder.min_price.clone(),
                    ungrouped: finder.ungrouped,
                    max_price: finder.max_price.clone(),
                    stats: finder.groups.saved(),
                    rarity: model.rarity.clone(),
                    item_level: (!model.level.min.is_empty() || !model.level.max.is_empty())
                        .then(|| model.level.clone()),
                },
                status: Some(model.status.clone()),
                currency: model.currency.clone(),
                indexed: model.indexed.clone(),
                sort: model.sort,
                descending: model.descending,
            });
        }
        let item = model
            .item()
            .filter(|_| model.visible && model.action == ItemAction::Evaluate)
            .ok_or("Open Evaluate to save a search")?;
        model.query()?;
        let mut filters = BTreeMap::new();
        for (row, filter) in item.modifiers.iter().zip(&model.filters) {
            if filter.enabled {
                let id = row.id.as_ref().ok_or("Unknown modifier")?;
                if filters.insert(id.clone(), filter.clone()).is_some() {
                    return Err("Multiple filters match the same modifier".into());
                }
            }
        }
        let conditions = item
            .conditions
            .iter()
            .zip(&model.conditions)
            .filter(|(_, on)| **on)
            .filter_map(|(c, _)| c.id.clone())
            .collect();
        let exchange = item.exchange_id.is_some();
        let name = if item.name.is_empty() {
            &item.base
        } else {
            &item.name
        };
        Ok(Self {
            folder: None,
            color: None,
            name: name.chars().take(64).collect(),
            criteria: Criteria::Evaluate(Box::new(EvaluateFilters {
                base_type: item.base.clone(),
                text: validate_item_text(model.text.clone())?,
                category: item.category.clone(),
                exchange_id: item.exchange_id.clone(),
                variant: (!item.variants.is_empty()).then(|| item.name.clone()),
                match_base: model.base,
                rarity: model.rarity.clone(),
                profile: model.profile,
                filters,
                conditions,
                level: model.level.clone(),
            })),
            status: if exchange {
                model.exchange_status.clone()
            } else {
                Some(model.status.clone())
            },
            currency: if exchange {
                model.quote.clone()
            } else {
                model.currency.clone()
            },
            indexed: if exchange {
                None
            } else {
                model.indexed.clone()
            },
            sort: model.sort,
            descending: model.descending,
        })
    }

    pub fn shareable(&self) -> bool {
        !matches!(self.criteria, Criteria::Evaluate(_))
    }

    pub fn share(&self) -> Result<Value, String> {
        let mut row = json!({"name":self.name,"sort_by":self.sort.key(),
            "sort": if self.descending {"desc"} else {"asc"}});
        if let Some(color) = &self.color {
            row["color"] = json!(color);
        }
        match &self.criteria {
            Criteria::Evaluate(_) => return Err("Only Market searches can be shared".into()),
            Criteria::Exchange { exchange } => {
                let mut draft = exchange.criteria()?;
                draft["status"] = json!(self.status);
                row["exchange"] = draft;
            }
            Criteria::Market {
                item,
                min_price,
                max_price,
                stats,
                ungrouped,
                rarity,
                item_level,
            } => {
                let groups = stats
                    .iter()
                    .map(|g| g.query(true))
                    .collect::<Result<Vec<_>, _>>()?;
                if groups.iter().any(Option::is_none) {
                    return Err("Empty stat group".into());
                }
                let mut draft = json!({"item":item,"status":self.status,"currency":self.currency,
                    "indexed":self.indexed,"groups":groups,"ungrouped":ungrouped});
                for (key, limit) in [("min_price", min_price), ("max_price", max_price)] {
                    if let Some(n) = parse_number(limit)? {
                        draft[key] = json!(n);
                    }
                }
                if let Some(rarity) = rarity {
                    draft["rarity"] = json!(rarity);
                }
                if let Some(level) = item_level {
                    draft["item_level"] = level.range()?;
                }
                row["market"] = draft;
            }
        }
        Ok(row)
    }

    pub fn from_shared(
        entry: crate::data::market_link::SharedEntry,
        catalog: &MarketCatalog,
    ) -> Result<Self, String> {
        use super::links::{bind_group, text};
        let sort = [
            ListingSort::Price,
            ListingSort::ItemLevel,
            ListingSort::RequiredLevel,
            ListingSort::GemLevel,
            ListingSort::Sockets,
            ListingSort::Dps,
            ListingSort::Quality,
            ListingSort::Listed,
            ListingSort::Stock,
        ]
        .into_iter()
        .find(|s| s.key() == entry.sort_by.as_deref().unwrap_or("price"))
        .ok_or("Unsupported sort")?;
        let descending = match entry.sort.as_deref() {
            None | Some("asc") => false,
            Some("desc") => true,
            _ => return Err("Unsupported sort direction".into()),
        };
        let (criteria, status, currency, indexed) = match (entry.market, entry.exchange) {
            (Some(m), None) => {
                let stats = m
                    .groups
                    .into_iter()
                    .map(|g| bind_group(g, &catalog.stats))
                    .collect::<Result<Vec<_>, _>>()?;
                let item_level = m.item_level.map(|level| Filter {
                    enabled: true,
                    min: text(level.min),
                    max: text(level.max),
                });
                (
                    Criteria::Market {
                        item: m.item,
                        min_price: text(m.min_price),
                        max_price: text(m.max_price),
                        stats,
                        ungrouped: m.ungrouped,
                        rarity: m.rarity,
                        item_level,
                    },
                    m.status,
                    m.currency,
                    m.indexed,
                )
            }
            (None, Some(x)) => {
                let resolve = |ids: Vec<String>| {
                    ids.into_iter()
                        .map(|id| {
                            catalog
                                .currencies
                                .iter()
                                .find(|c| c.id == id)
                                .cloned()
                                .ok_or("Exchange item no longer available")
                        })
                        .collect::<Result<Vec<_>, _>>()
                };
                let stock = x.stock.unwrap_or_default();
                let exchange = Exchange {
                    have: resolve(x.have)?,
                    want: resolve(x.want)?,
                    collapse: x.collapse,
                    min: text(stock.min),
                    max: text(stock.max),
                    picker: None,
                };
                (Criteria::Exchange { exchange }, x.status, None, None)
            }
            _ => return Err("Expected a Market search".into()),
        };
        Ok(Self {
            name: entry.name,
            color: entry.color,
            folder: None,
            criteria,
            status: Some(status),
            currency,
            indexed,
            sort,
            descending,
        })
    }

    pub fn summary(&self) -> String {
        match &self.criteria {
            Criteria::Evaluate(filters) => filters.summary(),
            Criteria::Exchange { exchange } => exchange.summary(),
            Criteria::Market {
                item,
                min_price,
                max_price,
                stats,
                ..
            } => {
                let mut label = item.base.clone();
                let count = stats
                    .iter()
                    .map(|g| g.filters.iter().filter(|f| !f.disabled).count())
                    .sum::<usize>();
                if count > 0 {
                    label.push_str(&format!(
                        "  /  {} {}",
                        count,
                        if count == 1 { "stat" } else { "stats" }
                    ));
                }
                if max_price.is_empty() && min_price.is_empty() {
                    return label;
                }
                let price = match (min_price.is_empty(), max_price.is_empty()) {
                    (true, _) => format!("Max {max_price}"),
                    (_, true) => format!("Min {min_price}"),
                    _ => format!("{min_price} - {max_price}"),
                };
                format!(
                    "{}  /  {} {}",
                    label,
                    price,
                    self.currency.as_deref().unwrap_or("exalted equiv.")
                )
            }
        }
    }

    pub(super) fn apply(&self, model: &mut EvaluateModel) -> Result<(), String> {
        for (key, value) in [
            ("status", &self.status),
            ("currency", &self.currency),
            ("indexed", &self.indexed),
        ] {
            if value.is_some() && !model.options(key).iter().any(|o| &o.id == value) {
                return Err(format!("Saved {key} is no longer available"));
            }
        }
        match &self.criteria {
            Criteria::Market {
                item,
                min_price,
                max_price,
                stats,
                ungrouped,
                rarity,
                item_level,
            } => {
                let finder = model.finder.as_mut().ok_or("Catalog not available")?;
                finder.restore(item, max_price, stats)?;
                finder.min_price.clone_from(min_price);
                finder.ungrouped = *ungrouped;
                model.rarity.clone_from(rarity);
                model.level = item_level.clone().unwrap_or_default();
                model.level.enabled = true;
            }
            Criteria::Evaluate(filters) => filters.apply(model)?,
            Criteria::Exchange { exchange } => {
                if !matches!(self.sort, ListingSort::Price | ListingSort::Stock)
                    || self.currency.is_some()
                    || self.indexed.is_some()
                {
                    return Err("Invalid saved exchange settings".into());
                }
                model
                    .exchange_editor_mut()
                    .ok_or("Exchange catalog not available")?
                    .clone_from(exchange);
            }
        }
        model.sort = self.sort;
        model.descending = self.descending;
        if model.exchange_editor().is_some() {
            model.exchange_status.clone_from(&self.status);
        } else if model.exchange_id().is_some() {
            model.exchange_status.clone_from(&self.status);
            model.quote.clone_from(&self.currency);
        } else {
            model.status = self.status.clone().ok_or("Saved status is missing")?;
            model.currency.clone_from(&self.currency);
            model.indexed.clone_from(&self.indexed);
        }
        model.query().map(|_| ())
    }
}

impl EvaluateFilters {
    fn summary(&self) -> String {
        let count = self.filters.len() + self.conditions.len() + usize::from(self.level.enabled);
        let kind = if count == 1 { "filter" } else { "filters" };
        format!("{}  /  {count} {kind}", self.base_type)
    }

    fn apply(&self, model: &mut EvaluateModel) -> Result<(), String> {
        let evaluation = model.evaluation.as_ref().ok_or("Item not available")?;
        let item = &evaluation.item;
        if item.base != self.base_type
            || item.exchange_id != self.exchange_id
            || item.category != self.category
            || item.trade_unavailable.is_some()
            || (self.level.enabled && item.item_level.is_none())
            || (!self.match_base && item.base_required)
        {
            return Err("Saved item no longer matches the trade catalog".into());
        }
        let variant = match &self.variant {
            Some(name) if item.variants.is_empty() && &item.name == name => None,
            Some(name) => Some(
                item.variants
                    .iter()
                    .position(|v| v == name)
                    .ok_or("Saved variant is no longer available")?,
            ),
            None if item.selecting_variant() => {
                return Err("Saved item now requires a variant".into());
            }
            None => None,
        };
        let mut matched = BTreeSet::new();
        for (row, filter) in item.modifiers.iter().zip(&mut model.filters) {
            filter.enabled = false;
            if let Some(id) = row.id.as_ref().filter(|_| row.supported)
                && let Some(saved) = self.filters.get(id)
            {
                if !saved.enabled || !matched.insert(id) {
                    return Err("Saved modifier is ambiguous".into());
                }
                filter.clone_from(saved);
            }
        }
        if matched.len() != self.filters.len() {
            return Err("A saved modifier is no longer available".into());
        }
        let mut remaining = self.conditions.clone();
        for (condition, enabled) in item.conditions.iter().zip(&mut model.conditions) {
            *enabled = condition.id.as_ref().is_some_and(|id| remaining.remove(id));
        }
        if !remaining.is_empty() {
            return Err("A saved item condition is no longer available".into());
        }
        model.profile = self
            .profile
            .filter(|profile| item.profiles.contains(profile));
        model.level.clone_from(&self.level);
        model.base = self.match_base;
        model.rarity.clone_from(&self.rarity);
        if let Some(index) = variant {
            model.choose_variant(index);
        }
        Ok(())
    }
}

impl EvaluateModel {
    pub fn begin_saved(&mut self, saved: SavedSearch, gate: &Gate) -> Result<u64, String> {
        let Criteria::Evaluate(filters) = &saved.criteria else {
            let id = if matches!(saved.criteria, Criteria::Exchange { .. }) {
                self.begin_exchange(gate)?
            } else {
                self.begin_market(gate)?
            };
            self.pending_search = Some(Box::new(saved));
            return Ok(id);
        };
        let text = validate_item_text(filters.text.clone())?;
        let id = self
            .try_begin_copy(ItemAction::Evaluate, gate)
            .ok_or("Item capture in progress")?;
        self.copied(id, text);
        self.pending_search = Some(Box::new(saved));
        Ok(id)
    }

    pub fn needs_stat_catalog(&self) -> bool {
        self.pending_search.as_ref().is_some_and(
            |s| matches!(&s.criteria, Criteria::Market { stats, .. } if !stats.is_empty()),
        )
    }

    /// Do not issue a less restrictive search if the refreshed catalog lost a
    /// selection. Retain the original criteria for retries after a transient error.
    pub fn apply_pending_search(&mut self) -> Result<bool, String> {
        let Some(saved) = self.pending_search.take() else {
            return Ok(false);
        };
        if let Err(error) = saved.apply(self) {
            self.pending_search = Some(saved);
            self.evaluation = None;
            if let Some(finder) = &mut self.finder {
                let exchange = finder.exchange.is_some().then(Exchange::default);
                **finder = Finder::default();
                finder.exchange = exchange;
            }
            self.failed(self.generation, error.clone());
            return Err(error);
        }
        Ok(true)
    }
}
