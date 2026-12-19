use crate::data::evaluation::MarketItem;
use regex::Regex;
use std::{collections::HashSet, sync::LazyLock};

#[derive(Debug)]
pub(crate) struct Bases(HashSet<String>);

impl Bases {
    pub fn from_items(items: Vec<MarketItem>) -> Option<Self> {
        let bases: HashSet<_> = items
            .into_iter()
            .map(|item| item.base)
            .filter(|name| !name.is_empty() && !name.contains('"'))
            .collect();
        (!bases.is_empty()).then_some(Self(bases))
    }

    // Match whole words, not fragments of a rare name. Ignore overlapping
    // shorter bases (Ring in Gold Ring), but never guess between two bases.
    fn identify<'a>(&self, name: &'a str) -> Option<&'a str> {
        let mut found: Option<&str> = None;
        let mut rest = name;
        loop {
            let mut prefix = rest;
            while !prefix.is_empty() {
                if self.0.contains(prefix) {
                    if found.is_some_and(|previous| previous != prefix) {
                        return None;
                    }
                    found = Some(prefix);
                    rest = &rest[prefix.len()..];
                    break;
                }
                prefix = prefix.rsplit_once(' ').map_or("", |(p, _)| p);
            }
            let Some((_, tail)) = rest.split_once(' ') else {
                break;
            };
            rest = tail;
        }
        found
    }
}

#[derive(Debug)]
pub(crate) struct Query {
    pub item: String,
    pub base: Option<String>,
}

impl Query {
    pub fn new(raw: &str, bases: Option<&Bases>) -> Option<Self> {
        static QUANTITY: LazyLock<Regex> =
            LazyLock::new(|| Regex::new(r"^[0-9]+(?:[.,][0-9]+)?\s+(?:[x×]\s+)?").unwrap());
        static TIER: LazyLock<Regex> =
            LazyLock::new(|| Regex::new(r"(?i)\s*\(T(?:ier )?([0-9]+)\)$").unwrap());

        let raw = raw.trim();
        if raw.is_empty() || raw.len() > 512 || raw.contains(char::is_control) {
            return None;
        }
        let name = QUANTITY.replace(raw, "");
        let name = name.trim();
        let (stem, tier) = match TIER.captures(name) {
            Some(c) => (&name[..c.get(0)?.start()], Some(c.get(1)?.as_str())),
            None => (name, None),
        };
        let mut item = stem.replace(',', "");
        if item.trim().is_empty() {
            return None;
        }
        let base = bases
            .and_then(|bases| bases.identify(stem))
            .map(|s| format!("\"{s}\""));
        if let Some(tier) = tier {
            item.push_str(" tier:");
            item.push_str(tier);
        }
        Some(Self { item, base })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn search_uses_item_not_quantity_and_preserves_tier_separately_from_type() {
        let bases = Bases(
            [
                "Ring",
                "Gold Ring",
                "Waystone",
                "Chaos Orb",
                "Orb of Augmentation",
            ]
            .map(str::to_string)
            .into(),
        );
        for (input, full, base) in [
            (
                "Tempest Coil Gold Ring of Ice",
                "Tempest Coil Gold Ring of Ice",
                "Gold Ring",
            ),
            ("1,000 Chaos Orb", "Chaos Orb", "Chaos Orb"),
            (
                "2 × Orb of Augmentation",
                "Orb of Augmentation",
                "Orb of Augmentation",
            ),
            (
                "Terror Carving Waystone (Tier 15)",
                "Terror Carving Waystone tier:15",
                "Waystone",
            ),
            ("Waystone (T7)", "Waystone tier:7", "Waystone"),
        ] {
            let q = Query::new(input, Some(&bases)).unwrap();
            assert_eq!(q.item, full);
            assert_eq!(q.base.unwrap(), format!("\"{base}\""));
        }
    }

    #[test]
    fn ambiguous_or_unknown_type_never_copies_an_empty_or_guessed_filter() {
        let bases = Bases(["Ring", "Charm"].map(str::to_string).into());
        for name in ["Ringing Charmstone", "Ring Charm", "Unknown"] {
            assert!(Query::new(name, Some(&bases)).unwrap().base.is_none());
        }
        let q = Query::new("Gift, of Winter Ring", None).unwrap();
        assert_eq!(q.item, "Gift of Winter Ring");
        assert!(q.base.is_none());
        assert!(Query::new("(T12)", None).is_none());
        assert!(Query::new("abc\nxyz", None).is_none());
    }
}
