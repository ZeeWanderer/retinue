pub(crate) mod audio;
pub(crate) mod ledger;
pub(super) mod messages;
pub(crate) mod replies;
pub(crate) mod stash;
pub(crate) mod window;

#[derive(Clone, Copy, Debug, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
#[serde(default)]
pub(crate) struct Options {
    pub enabled: bool,
    pub outgoing: bool,
    pub collapse: bool,
    pub copy_party_on_done: bool,
    pub request_volume: u8,
    pub arrival_volume: u8,
    pub window: window::Window,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            enabled: false,
            outgoing: true,
            collapse: true,
            copy_party_on_done: false,
            request_volume: 75,
            arrival_volume: 75,
            window: Default::default(),
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) struct Location {
    pub tab: String,
    pub column: u16,
    pub row: u16,
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) struct Offer {
    pub incoming: bool,
    pub outgoing_request: Option<String>,
    pub player: String,
    pub league: String,
    pub item: String,
    pub price: Option<String>,
    pub location: Option<Location>,
}

impl Offer {
    pub fn same_request(&self, other: &Self) -> bool {
        fn same(a: &str, b: &str) -> bool {
            a.chars()
                .filter(|c| !c.is_whitespace())
                .eq(b.chars().filter(|c| !c.is_whitespace()))
        }
        self.incoming == other.incoming
            && self.player == other.player
            && same(&self.item, &other.item)
            && same(&self.league, &other.league)
            && same(
                self.price.as_deref().unwrap_or_default(),
                other.price.as_deref().unwrap_or_default(),
            )
            && self.location == other.location
    }
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) enum Event {
    Offer(Offer),
    Presence { player: String, here: bool },
}
