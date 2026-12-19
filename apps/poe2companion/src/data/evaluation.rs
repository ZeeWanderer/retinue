use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Choice {
    pub id: Option<String>,
    pub text: String,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Property {
    pub text: String,
    #[serde(default)]
    pub spans: Vec<PropertySpan>,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct PropertySpan {
    pub start: usize,
    pub end: usize,
    pub kind: u32,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Affix {
    pub affix: Option<String>,
    pub tier: Option<u32>,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Modifier {
    pub decorator: Option<Affix>,
    #[serde(default)]
    pub augmented: bool,
    pub warning_id: Option<String>,
    pub warning_roll: Option<f64>,
    pub tier_info: Option<TierInfo>,
    pub key: String,
    pub text: String,
    pub section: String,
    pub id: Option<String>,
    pub min: Option<f64>,
    pub max: Option<f64>,
    pub supported: bool,
    pub resolution: Option<String>,
    #[serde(default)]
    pub selected: bool,
    #[serde(default)]
    pub quick_selected: bool,
    #[serde(default)]
    pub exact_selected: bool,
    #[serde(default)]
    pub base_selected: bool,
    #[serde(default)]
    pub hidden: bool,
    #[serde(default)]
    pub ranges: ProfileRanges,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct TierInfo {
    pub current: u32,
    pub count: Option<u32>,
    pub max: Option<u32>,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Range {
    pub min: Option<f64>,
    pub max: Option<f64>,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct ProfileRanges {
    pub allmods: Range,
    #[serde(default)]
    pub fuzzy: Range,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Condition {
    pub id: Option<String>,
    pub text: String,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Item {
    pub waystone_catalog: Option<String>,
    #[serde(default)]
    pub variants: Vec<String>,
    pub exchange_id: Option<String>,
    pub stack_size: Option<u32>,
    pub name: String,
    pub base: String,
    pub rarity: String,
    pub category: Option<String>,
    pub ranking_status: Option<String>,
    #[serde(default)]
    pub base_required: bool,
    #[serde(default)]
    pub auto_search: bool,
    #[serde(default)]
    pub profiles: Vec<Profile>,
    pub default_profile: Option<Profile>,
    pub profile_category: Option<ProfileCategory>,
    #[serde(default)]
    pub custom_profiles: Vec<ProfileSelection>,
    pub trade_unavailable: Option<String>,
    pub item_level: Option<u32>,
    #[serde(default)]
    pub properties: Vec<Property>,
    #[serde(default)]
    pub modifiers: Vec<Modifier>,
    #[serde(default)]
    pub conditions: Vec<Condition>,
    #[serde(default)]
    pub corrupted: bool,
    #[serde(default)]
    pub unidentified: bool,
}

impl Item {
    pub fn selecting_variant(&self) -> bool {
        self.name.is_empty() && !self.variants.is_empty()
    }
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct League {
    pub id: String,
    pub text: String,
}

#[derive(Clone, Debug, Deserialize, Serialize, PartialEq, Eq)]
pub struct MarketItem {
    pub base: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
}

#[derive(Clone, Debug, Deserialize, Serialize, PartialEq, Eq)]
pub struct CatalogChoice {
    pub id: String,
    pub text: String,
}

#[derive(Clone, Debug, Deserialize, Serialize, PartialEq, Eq)]
pub struct MarketStat {
    pub id: String,
    pub text: String,
    pub numeric: bool,
    // Favorites only persist the chosen option. Rebind to current choices on Run.
    #[serde(default, skip_serializing)]
    pub options: Vec<CatalogChoice>,
}

#[derive(Clone, Debug, Deserialize)]
pub struct MarketCatalog {
    #[serde(default)]
    pub currencies: Vec<CatalogChoice>,
    #[serde(default)]
    pub items: Vec<MarketItem>,
    #[serde(default)]
    pub stats: Vec<MarketStat>,
    pub leagues: Vec<League>,
    pub league: String,
    pub search_options: BTreeMap<String, Vec<Choice>>,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Evaluation {
    pub item: Item,
    pub leagues: Vec<League>,
    pub league: String,
    #[serde(default)]
    pub search_options: BTreeMap<String, Vec<Choice>>,
    #[serde(default)]
    pub prediction_available: bool,
}

#[derive(Clone, Debug, Deserialize)]
pub struct Inspection {
    pub item: Item,
    pub wiki_url: String,
}

#[derive(Clone, Debug, Default, Deserialize)]
pub struct Estimate {
    pub amount: f64,
    pub currency: String,
    pub uncertainty: Option<Uncertainty>,
    #[serde(default)]
    pub history: Vec<f64>,
    #[serde(default)]
    pub sample_times: Vec<u64>,
    pub source_league: Option<String>,
    #[serde(default)]
    pub suggested_filters: Vec<String>,
    #[serde(default)]
    pub lowering_filters: Vec<String>,
}

#[derive(Clone, Debug, Deserialize)]
pub struct Uncertainty {
    pub low: f64,
    pub high: f64,
    pub confidence: f64,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Listing {
    #[serde(skip)]
    pub fetched_index: usize,
    #[serde(default)]
    pub stat_ids: Vec<String>,
    pub stock: Option<u32>,
    pub lot: Option<f64>,
    pub id: String,
    pub name: String,
    pub base: String,
    pub item_level: Option<u32>,
    pub gem_level: Option<u32>,
    pub required_level: Option<u32>,
    pub gem_sockets: Option<u32>,
    pub dps: Option<f64>,
    pub item: Option<Item>,
    #[serde(default, rename = "type")]
    pub trade_type: String,
    #[serde(default)]
    pub quality: u32,
    pub indexed_at: Option<u64>,
    pub amount: f64,
    pub currency: String,
    pub account: String,
    pub online: bool,
    pub indexed: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RateRequest {
    pub generation: u64,
    pub search_id: String,
    pub currencies: Vec<String>,
}

#[derive(Debug, Deserialize)]
pub struct ListingRate {
    pub currency: String,
    pub factor: f64,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
pub struct Results {
    pub search_id: String,
    pub url: String,
    pub total: u64,
    #[serde(default)]
    pub returned: u64,
    pub listings: Vec<Listing>,
    #[serde(default)]
    pub next_offset: Option<u32>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ListingSort {
    Stock,
    #[default]
    Price,
    ItemLevel,
    RequiredLevel,
    GemLevel,
    Sockets,
    Dps,
    Quality,
    Listed,
}

impl ListingSort {
    pub fn key(self) -> &'static str {
        match self {
            Self::Price => "price",
            Self::Stock => "stock",
            Self::ItemLevel => "ilvl",
            Self::RequiredLevel => "lvl",
            Self::GemLevel => "gem_level",
            Self::Sockets => "gem_sockets",
            Self::Dps => "dps",
            Self::Quality => "quality",
            Self::Listed => "indexed",
        }
    }
}

#[derive(Debug, Deserialize)]
pub struct Restoration {
    pub results: Option<Results>,
    pub auto_search_allowed: bool,
}

#[derive(Clone, Debug, Deserialize)]
pub struct ListingPage {
    pub search_id: String,
    pub offset: u32,
    pub next_offset: Option<u32>,
    pub listings: Vec<Listing>,
}

#[derive(Clone, Copy, Debug, Deserialize, Serialize, PartialEq, Eq, Hash)]
pub enum Profile {
    #[serde(rename = "bases")]
    Base,
    #[serde(rename = "nomods")]
    Quick,
    #[serde(rename = "allmods")]
    Exact,
    #[serde(rename = "fuzzy")]
    Broad,
    Custom(u32),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum ProfileCategory {
    Nonunique,
    Unique,
    Base,
    Unmodifiable,
    RelicFlask,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct ProfileSelection {
    pub id: u32,
    pub rows: Vec<ProfileRow>,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct ProfileRow {
    pub enabled: bool,
    pub bounds: Range,
}

impl Profile {
    pub fn label(self) -> &'static str {
        match self {
            Self::Base => "Crafting Base",
            Self::Quick => "Quick Price",
            Self::Exact => "Exact Match",
            Self::Broad => "Broad (-10%)",
            Self::Custom(_) => "Custom",
        }
    }
}
