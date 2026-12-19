use super::{CatalogChoice, EvaluateModel, ListingSort, MarketCatalog, Results, Value, json};
use serde::{Deserialize, Serialize};
use std::collections::HashSet;

#[derive(Clone, Copy, Debug, Eq, PartialEq, Hash)]
pub enum Side {
    Have,
    Want,
}

impl Side {
    pub fn label(self) -> &'static str {
        match self {
            Self::Have => "Have",
            Self::Want => "Want",
        }
    }
    pub fn opposite(self) -> Self {
        match self {
            Self::Have => Self::Want,
            Self::Want => Self::Have,
        }
    }
}

#[derive(Clone, Default, Serialize, Deserialize)]
pub struct Exchange {
    pub(super) have: Vec<CatalogChoice>,
    pub(super) want: Vec<CatalogChoice>,
    pub collapse: bool,
    pub min: String,
    pub max: String,
    #[serde(skip)]
    pub picker: Option<Side>,
}

impl Exchange {
    const LIMIT: usize = 32;

    pub(super) fn initialize(&mut self, catalog: &MarketCatalog) {
        if let Some(quote) = catalog.currencies.iter().find(|c| c.id == "exalted") {
            self.have.push(quote.clone());
        }
    }

    pub fn side(&self, side: Side) -> &[CatalogChoice] {
        match side {
            Side::Have => &self.have,
            Side::Want => &self.want,
        }
    }

    pub fn label(&self, side: Side) -> String {
        self.side(side)
            .iter()
            .map(|c| c.text.as_str())
            .collect::<Vec<_>>()
            .join(", ")
    }

    pub fn summary(&self) -> String {
        format!("{} -> {}", self.label(Side::Have), self.label(Side::Want))
    }

    pub fn name<'a>(&'a self, id: &'a str) -> &'a str {
        self.have
            .iter()
            .chain(&self.want)
            .find(|c| c.id == id)
            .map_or(id, |c| c.text.as_str())
    }

    pub fn swap(&mut self) {
        let reset_group = self.have.len() != self.want.len();
        std::mem::swap(&mut self.have, &mut self.want);
        if reset_group {
            self.collapse = self.want.len() > 1;
        }
    }

    pub fn clear(&mut self) {
        match self.picker {
            Some(Side::Have) => self.have.clear(),
            Some(Side::Want) => {
                self.want.clear();
                self.collapse = false;
            }
            None => {}
        }
    }

    pub(super) fn toggle(&mut self, choice: &CatalogChoice) -> Result<(), String> {
        let side = self.picker.ok_or("Select Have or Want")?;
        if self.side(side.opposite()).contains(choice) {
            return Err("Choose different items on each side".into());
        }
        let entries = match side {
            Side::Have => &mut self.have,
            Side::Want => &mut self.want,
        };
        if let Some(index) = entries.iter().position(|c| c == choice) {
            entries.remove(index);
        } else if entries.len() >= Self::LIMIT {
            return Err("Select up to 32 items per side".into());
        } else {
            entries.push(choice.clone());
        }
        if side == Side::Want {
            self.collapse = self.want.len() > 1;
        }
        Ok(())
    }

    pub fn single_pair(&self) -> bool {
        self.have.len() == 1 && self.want.len() == 1
    }

    pub(super) fn query(&self, model: &EvaluateModel) -> Result<Value, String> {
        if self.picker.is_some() {
            return Err("Finish selecting exchange items".into());
        }
        let catalog = model.catalog().ok_or("Load the exchange catalog")?;
        let mut seen = HashSet::new();
        for side in [Side::Have, Side::Want] {
            let entries = self.side(side);
            if entries.is_empty() || entries.len() > Self::LIMIT {
                return Err(format!("Choose 1 to 32 items for {}", side.label()));
            }
            for choice in entries {
                if !seen.insert(&choice.id) || !catalog.currencies.contains(choice) {
                    return Err("Exchange selection no longer matches the catalog".into());
                }
            }
        }
        if !model
            .options("status")
            .iter()
            .any(|o| o.id.is_some() && o.id == model.exchange_status)
        {
            return Err("Select an exchange status".into());
        }
        let mut request = self.criteria()?;
        request["op"] = json!("exchange_search");
        request["league"] = json!(model.league);
        request["status"] = json!(model.exchange_status);
        Ok(request)
    }

    pub(super) fn criteria(&self) -> Result<Value, String> {
        let mut request = json!({
            "collapse":self.collapse,
            "have":self.have.iter().map(|c| &c.id).collect::<Vec<_>>(),
            "want":self.want.iter().map(|c| &c.id).collect::<Vec<_>>(),
        });
        let mut floor = 1;
        for (key, text) in [("min", &self.min), ("max", &self.max)] {
            if text.is_empty() {
                continue;
            }
            let n = text
                .parse::<u32>()
                .ok()
                .filter(|n| (1..=1_000_000_000).contains(n))
                .ok_or("Stock must be a positive whole number up to 1000000000")?;
            if n < floor {
                return Err("Minimum stock must not exceed maximum".into());
            }
            floor = n;
            request["stock"][key] = json!(n);
        }
        Ok(request)
    }
}

impl EvaluateModel {
    pub fn exchange_editor(&self) -> Option<&Exchange> {
        self.finder.as_ref()?.exchange.as_ref()
    }

    pub fn exchange_editor_mut(&mut self) -> Option<&mut Exchange> {
        self.finder.as_mut()?.exchange.as_mut()
    }

    pub fn begin_exchange(&mut self, gate: &retinue_client::reload::Gate) -> Result<u64, String> {
        let id = self.begin_market(gate)?;
        self.finder.as_mut().unwrap().exchange = Some(Exchange::default());
        self.exchange_status = Some("online".into());
        self.level.enabled = false;
        Ok(id)
    }

    pub fn toggle_exchange_choice(&mut self, row: usize) {
        let Some(finder) = &mut self.finder else {
            return;
        };
        let Some(exchange) = &mut finder.exchange else {
            return;
        };
        let Some(choice) = finder
            .catalog
            .as_ref()
            .and_then(|c| c.currencies.get(*finder.matches.get(row)?))
        else {
            return;
        };
        match exchange.toggle(choice) {
            Ok(()) => self.invalidate(),
            Err(message) => self.error = Some(message),
        }
    }

    pub(super) fn sort_offers(&mut self) {
        // Exchange returns all offers at once. Mixed units cannot be ranked by a ratio.
        if !self.exchange_editor().is_some_and(Exchange::single_pair) {
            return;
        }
        let Some(Results { listings, .. }) = &mut self.results else {
            return;
        };
        listings.sort_by(|a, b| {
            let order = match self.sort {
                ListingSort::Stock => a.stock.cmp(&b.stock),
                _ => (a.amount / a.lot.unwrap_or(1.)).total_cmp(&(b.amount / b.lot.unwrap_or(1.))),
            };
            (if self.descending {
                order.reverse()
            } else {
                order
            })
            .then_with(|| a.id.cmp(&b.id))
        });
    }
}
