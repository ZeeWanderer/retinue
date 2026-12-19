use super::{CatalogChoice, MarketStat, Value, json, parse_number};
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum GroupMode {
    #[default]
    And,
    Not,
    If,
    Count,
    Mercenary,
}

impl GroupMode {
    pub const ALL: [Self; 5] = [Self::And, Self::Not, Self::If, Self::Count, Self::Mercenary];

    pub fn name(self) -> &'static str {
        match self {
            Self::And => "And",
            Self::Not => "Not",
            Self::If => "If",
            Self::Count => "Count",
            Self::Mercenary => "Mercenary",
        }
    }

    pub fn accepts(self, stat: &MarketStat) -> bool {
        self != Self::Mercenary || stat.source() == "mercenary"
    }
}

#[derive(Clone, Serialize, Deserialize)]
pub struct StatFilter {
    pub stat: MarketStat,
    pub min: String,
    pub max: String,
    pub option: Option<CatalogChoice>,
    pub disabled: bool,
}

impl StatFilter {
    pub fn new(stat: MarketStat) -> Self {
        Self {
            stat,
            min: String::new(),
            max: String::new(),
            option: None,
            disabled: false,
        }
    }

    fn query(&self) -> Result<Value, String> {
        let mut row = json!({"id": self.stat.id});
        let min = parse_number(&self.min)?;
        let max = parse_number(&self.max)?;
        if !self.stat.numeric && (min.is_some() || max.is_some()) {
            return Err("This stat does not accept a range".into());
        }
        if min.zip(max).is_some_and(|(a, b)| a > b) {
            return Err("Minimum must not exceed maximum".into());
        }
        if let Some(n) = min {
            row["min"] = json!(n);
        }
        if let Some(n) = max {
            row["max"] = json!(n);
        }
        if let Some(choice) = &self.option {
            if !self.stat.options.contains(choice) {
                return Err("Stat option no longer available".into());
            }
            row["option"] = json!(choice.id);
        } else if !self.stat.options.is_empty() {
            return Err("Choose a stat option".into());
        }
        Ok(row)
    }
}

#[derive(Default, Clone, Serialize, Deserialize)]
pub struct StatGroup {
    pub mode: GroupMode,
    pub min: String,
    pub max: String,
    pub filters: Vec<StatFilter>,
}

impl StatGroup {
    pub fn set_mode(&mut self, mode: GroupMode) -> bool {
        if self.mode == mode || !self.filters.iter().all(|f| mode.accepts(&f.stat)) {
            return false;
        }
        self.mode = mode;
        self.min = if mode == GroupMode::Count {
            "1".into()
        } else {
            String::new()
        };
        self.max.clear();
        true
    }

    pub(super) fn query(&self, preserve_disabled: bool) -> Result<Option<Value>, String> {
        let filters = self
            .filters
            .iter()
            .filter(|f| preserve_disabled || !f.disabled)
            .map(|f| {
                let mut row = f.query()?;
                if f.disabled {
                    row["disabled"] = json!(true);
                }
                Ok(row)
            })
            .collect::<Result<Vec<_>, String>>()?;
        if filters.is_empty() {
            return Ok(None);
        }
        let mut group = json!({"mode":self.mode, "filters":filters});
        match self.mode {
            GroupMode::Count => {
                if self.min.is_empty() && self.max.is_empty() {
                    return Err("Enter a minimum or maximum count".into());
                }
                let mut min = 0;
                for (key, text) in [("min", &self.min), ("max", &self.max)] {
                    if text.is_empty() {
                        continue;
                    }
                    let n = text
                        .parse::<usize>()
                        .map_err(|_| "Count must be a whole number")?;
                    if n > filters.len() {
                        return Err("Count exceeds enabled stats".into());
                    }
                    if n < min {
                        return Err("Minimum must not exceed maximum".into());
                    }
                    min = n;
                    group[key] = json!(n);
                }
            }
            GroupMode::Mercenary if self.max.is_empty() => {
                if !self.min.is_empty() {
                    let n = self
                        .min
                        .parse::<u32>()
                        .ok()
                        .filter(|n| *n > 0)
                        .ok_or("Enter a positive skill minimum")?;
                    group["min"] = json!(n);
                }
            }
            _ if !self.min.is_empty() || !self.max.is_empty() => {
                return Err("Unexpected group bounds".into());
            }
            _ => {}
        }
        Ok(Some(group))
    }
}

/// Keep the first empty group as the editor's starting point, not a search condition.
pub struct StatGroups {
    entries: Vec<StatGroup>,
    active: usize,
    pub page: usize,
}

impl Default for StatGroups {
    fn default() -> Self {
        Self {
            entries: vec![StatGroup::default()],
            active: 0,
            page: 0,
        }
    }
}

impl StatGroups {
    pub const LIMIT: usize = 32;

    pub fn current(&self) -> &StatGroup {
        &self.entries[self.active]
    }
    pub fn current_mut(&mut self) -> &mut StatGroup {
        &mut self.entries[self.active]
    }
    pub fn index(&self) -> usize {
        self.active
    }
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn count(&self) -> usize {
        self.entries.iter().map(|g| g.filters.len()).sum()
    }

    pub fn can_add(&self) -> bool {
        self.count() < Self::LIMIT && self.entries.iter().all(|g| !g.filters.is_empty())
    }

    pub fn select(&mut self, index: usize) {
        if index < self.len() {
            self.active = index;
            self.page = 0;
        }
    }

    pub fn add(&mut self) -> bool {
        if !self.can_add() {
            return false;
        }
        self.entries.push(StatGroup::default());
        self.select(self.len() - 1);
        true
    }

    pub fn remove(&mut self) {
        if self.len() > 1 {
            self.entries.remove(self.active);
            self.select(self.active.min(self.len() - 1));
        }
    }

    pub(super) fn append_listing(
        &mut self,
        ids: &[String],
        catalog: &[MarketStat],
    ) -> Result<(), String> {
        if ids.is_empty() || self.count() + ids.len() > Self::LIMIT {
            return Err("Listing does not fit the 32-stat limit".into());
        }
        let mut filters = Vec::with_capacity(ids.len());
        for id in ids {
            let stat = catalog
                .iter()
                .find(|s| &s.id == id)
                .ok_or("Some listing stats are not in the trade catalog")?;
            filters.push(StatFilter::new(stat.clone()));
        }
        // Only change the draft once all IDs have resolved. Reuse an empty
        // placeholder, never the group the user is currently editing.
        self.entries.retain(|g| !g.filters.is_empty());
        self.entries.push(StatGroup {
            filters,
            ..Default::default()
        });
        self.select(self.len() - 1);
        Ok(())
    }

    pub fn saved(&self) -> Vec<StatGroup> {
        self.entries
            .iter()
            .filter(|g| !g.filters.is_empty())
            .cloned()
            .collect()
    }

    pub fn restore(&mut self, saved: &[StatGroup], catalog: &[MarketStat]) -> Result<(), String> {
        if saved.is_empty() {
            *self = Self::default();
            return Ok(());
        }
        if saved.len() > Self::LIMIT
            || saved.iter().map(|g| g.filters.len()).sum::<usize>() > Self::LIMIT
        {
            return Err("Too many stat filters".into());
        }
        let mut entries = saved.to_vec();
        for g in &mut entries {
            if g.filters.is_empty() {
                return Err("Empty saved stat group".into());
            }
            let mut seen = std::collections::BTreeSet::new();
            for f in &mut g.filters {
                let current = catalog
                    .iter()
                    .find(|s| s.id == f.stat.id)
                    .ok_or("Saved stat no longer available")?;
                if current.numeric != f.stat.numeric
                    || current.text != f.stat.text
                    || !g.mode.accepts(current)
                    || !seen.insert(&current.id)
                    || f.option
                        .as_ref()
                        .is_some_and(|v| !current.options.contains(v))
                {
                    return Err("Saved stat filters no longer match the trade catalog".into());
                }
                f.stat.clone_from(current);
            }
        }
        *self = Self {
            entries,
            active: 0,
            page: 0,
        };
        Ok(())
    }

    pub fn query(&self) -> Result<Vec<Value>, String> {
        self.encode(false)
    }

    pub(super) fn encode(&self, preserve_disabled: bool) -> Result<Vec<Value>, String> {
        self.entries
            .iter()
            .enumerate()
            .filter_map(|(index, group)| {
                group
                    .query(preserve_disabled)
                    .map_err(|err| format!("Group {}: {err}", index + 1))
                    .transpose()
            })
            .collect()
    }
}
