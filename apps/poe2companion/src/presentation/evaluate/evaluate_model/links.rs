use super::*;
use crate::data::market_link::{Group, MarketLink};
use retinue_client::reload::Gate;

pub(super) fn text(value: Option<impl ToString>) -> String {
    value.map(|n| n.to_string()).unwrap_or_default()
}

pub(super) fn bind_group(group: Group, catalog: &[MarketStat]) -> Result<StatGroup, String> {
    let mode = GroupMode::ALL
        .into_iter()
        .find(|m| m.name().eq_ignore_ascii_case(&group.mode))
        .ok_or("Unsupported group in trade link")?;
    let mut filters = Vec::with_capacity(group.filters.len());
    for row in group.filters {
        let stat = catalog
            .iter()
            .find(|s| s.id == row.id)
            .ok_or("Trade stat not available")?;
        let option = row
            .option
            .map(|id| {
                stat.options
                    .iter()
                    .find(|o| o.id == id)
                    .cloned()
                    .ok_or("Stat option not available")
            })
            .transpose()?;
        filters.push(StatFilter {
            stat: stat.clone(),
            min: text(row.min),
            max: text(row.max),
            option,
            disabled: row.disabled,
        });
    }
    Ok(StatGroup {
        mode,
        min: text(group.min),
        max: text(group.max),
        filters,
    })
}

impl EvaluateModel {
    pub fn export_link(&self) -> Result<Value, String> {
        let finder = self
            .finder
            .as_ref()
            .ok_or("Open an item or exchange search first")?;
        let mut query = self.query()?;
        if finder.exchange.is_some() {
            Ok(json!({"op":"market_link","exchange":query}))
        } else {
            // Unlike an active search, a site link also carries disabled rows.
            query["groups"] = Value::Array(finder.groups.encode(true)?);
            Ok(json!({"op":"market_link","market":query}))
        }
    }

    pub fn import_link(&mut self, link: MarketLink, gate: &Gate) -> Result<(), String> {
        // Build and validate the replacement before relinquishing the open search.
        let mut draft = Self::new(self.league.clone());
        let mut finder = Finder::default();
        if matches!(&link, MarketLink::Exchange { .. }) {
            finder.exchange = Some(Exchange::default());
        }
        draft.finder = Some(Box::new(finder));
        let (catalog, entry) = match link {
            MarketLink::Item { catalog, market } => (catalog, (Some(market), None)),
            MarketLink::Exchange { catalog, exchange } => (catalog, (None, Some(exchange))),
            _ => return Err("Expected a trade query".into()),
        };
        let entry = crate::data::market_link::SharedEntry {
            name: String::new(),
            color: None,
            parent: None,
            market: entry.0,
            exchange: entry.1,
            sort_by: None,
            sort: None,
        };
        let filters = saved::SavedSearch::from_shared(entry, &catalog)?;
        draft.catalog_loaded(0, catalog);
        filters.apply(&mut draft)?;
        self.begin_market(gate)?;
        self.finder = draft.finder;
        self.level = draft.level;
        if self.exchange_editor().is_some() {
            self.exchange_status = draft.exchange_status;
        } else {
            self.rarity = draft.rarity;
            self.indexed = draft.indexed;
            self.status = draft.status;
            self.currency = draft.currency;
        }
        self.loading = false;
        self.update_league();
        Ok(())
    }
}
