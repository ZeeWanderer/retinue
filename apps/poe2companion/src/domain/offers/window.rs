#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum Visibility {
    #[default]
    WithOffers,
    Always,
    Hidden,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
#[serde(default)]
pub(crate) struct Window {
    pub visibility: Visibility,
    pub compact: bool,
    pub bottom_up: bool,
    pub pinned: bool,
    pub height: u8,
    pub opacity: u8,
    // Fractions of the available horizontal span and the distance from the
    // growing edge, in units of 1/u16::MAX. None follows the inventory.
    pub position: Option<[u16; 2]>,
}

impl Default for Window {
    fn default() -> Self {
        Self {
            visibility: Visibility::WithOffers,
            compact: false,
            bottom_up: false,
            pinned: false,
            height: 30,
            opacity: 60,
            position: None,
        }
    }
}
