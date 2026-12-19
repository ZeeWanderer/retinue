use super::evaluation::{MarketCatalog, MarketItem, Range};
use serde::Deserialize;

#[derive(Deserialize)]
#[serde(untagged)]
pub enum MarketLink {
    Code {
        code: String,
    },
    Library {
        catalog: MarketCatalog,
        entries: Vec<SharedEntry>,
    },
    Export {
        url: String,
    },
    Item {
        catalog: MarketCatalog,
        market: ItemDraft,
    },
    Exchange {
        catalog: MarketCatalog,
        exchange: ExchangeDraft,
    },
}

#[derive(Deserialize)]
pub struct ItemDraft {
    pub item: MarketItem,
    pub status: String,
    pub rarity: Option<String>,
    pub currency: Option<String>,
    pub indexed: Option<String>,
    pub min_price: Option<f64>,
    pub max_price: Option<f64>,
    pub ungrouped: bool,
    pub item_level: Option<Range>,
    pub groups: Vec<Group>,
}

#[derive(Deserialize)]
pub struct Group {
    pub mode: String,
    pub min: Option<u32>,
    pub max: Option<u32>,
    pub filters: Vec<Stat>,
}

#[derive(Deserialize)]
pub struct Stat {
    pub id: String,
    pub min: Option<f64>,
    pub max: Option<f64>,
    pub option: Option<String>,
    pub disabled: bool,
}

#[derive(Deserialize)]
pub struct ExchangeDraft {
    pub have: Vec<String>,
    pub want: Vec<String>,
    pub status: String,
    pub collapse: bool,
    pub stock: Option<Range>,
}

#[derive(Deserialize)]
pub struct SharedEntry {
    pub name: String,
    pub color: Option<String>,
    pub parent: Option<usize>,
    pub market: Option<ItemDraft>,
    pub exchange: Option<ExchangeDraft>,
    pub sort_by: Option<String>,
    pub sort: Option<String>,
}
