use retinue_client::paths::{Base, Game, Paths, create_private_dir_all};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::PathBuf;

pub mod keys;
pub mod profiles;
pub(crate) mod tips;
pub(crate) mod waystones;

#[derive(Clone, Copy, Debug, PartialEq, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Warning {
    Any,
    Minimum(f64),
    Maximum(f64),
}

impl Warning {
    pub fn matches(self, roll: Option<f64>) -> Option<bool> {
        Some(match self {
            Self::Any => true,
            Self::Minimum(value) => roll? >= value,
            Self::Maximum(value) => roll? <= value,
        })
    }
}

pub type Warnings = BTreeMap<String, Warning>;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum AfkRecap {
    #[default]
    Off,
    Mini,
    Full,
}

impl AfkRecap {
    pub fn next(self) -> Self {
        match self {
            Self::Off => Self::Mini,
            Self::Mini => Self::Full,
            Self::Full => Self::Off,
        }
    }
}

#[derive(Deserialize, Serialize)]
#[serde(default)]
pub(crate) struct Preferences {
    pub(crate) league: String,
    pub(crate) scale: f32,
    pub(crate) status: String,
    pub(crate) show_xp: bool,
    pub(crate) show_mini: bool,
    pub(crate) afk_recap: AfkRecap,
    pub(crate) area_log: bool,
    pub(crate) trade_offers: super::offers::Options,
    #[serde(deserialize_with = "super::offers::replies::read")]
    pub(crate) trade_replies: super::offers::replies::Replies,
    pub(crate) market_alerts: super::live_search::Mode,
    pub(crate) corner_button: bool,
    pub(crate) tips: Option<tips::Completed>,
    pub(crate) note_wheel: bool,
    #[serde(deserialize_with = "keys::read")]
    pub(crate) keys: keys::Keys,
    #[serde(deserialize_with = "super::presets::read")]
    pub(crate) presets: super::presets::Presets,
    pub(crate) trade_language: super::trade_site::TradeLanguage,
    #[serde(deserialize_with = "read_profiles")]
    pub(crate) profiles: profiles::Profiles,
    pub(crate) waystone_warnings: Warnings,
}
fn read_profiles<'de, D: serde::Deserializer<'de>>(
    data: D,
) -> Result<profiles::Profiles, D::Error> {
    // An incompatible profile must not discard unrelated settings or Waystone warnings.
    let value = serde_json::Value::deserialize(data)?;
    Ok(serde_json::from_value::<profiles::Profiles>(value)
        .ok()
        .filter(|profiles| profiles.validate().is_ok())
        .unwrap_or_default())
}
impl Default for Preferences {
    fn default() -> Self {
        Self {
            league: String::new(),
            scale: 1.0,
            status: "securable".into(),
            show_xp: false,
            show_mini: false,
            afk_recap: AfkRecap::Off,
            area_log: false,
            trade_offers: Default::default(),
            trade_replies: Default::default(),
            market_alerts: Default::default(),
            corner_button: false,
            tips: None,
            note_wheel: false,
            keys: keys::Keys::default(),
            presets: Default::default(),
            trade_language: Default::default(),
            profiles: profiles::Profiles::default(),
            waystone_warnings: waystones::defaults(),
        }
    }
}
impl Preferences {
    fn path() -> PathBuf {
        Paths::from_env()
            .game_directory(Base::Config, Game::Poe2)
            .join("companion/evaluate.json")
    }
    pub(crate) fn load() -> Self {
        Self::read(std::fs::read(Self::path()))
    }
    fn read(file: std::io::Result<Vec<u8>>) -> Self {
        let mut preferences = match file {
            Ok(bytes) => serde_json::from_slice::<Self>(&bytes).unwrap_or_default(),
            // Do not enroll existing players when upgrading their settings.
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Self {
                tips: Some(Default::default()),
                ..Default::default()
            },
            Err(_) => Self::default(),
        };
        if !preferences.scale.is_finite() {
            preferences.scale = 1.0;
        }
        preferences.scale = preferences.scale.clamp(0.75, 2.0);
        if preferences.keys.validate(&preferences.presets).is_err() {
            preferences.keys = keys::Keys::default();
        }
        preferences
    }
    pub(crate) fn save(&self) -> Result<(), String> {
        save_json(Self::path(), self)
    }
}

pub(crate) fn save_json(path: PathBuf, data: &impl Serialize) -> Result<(), String> {
    create_private_dir_all(path.parent().unwrap()).map_err(|e| e.to_string())?;
    let tmp = path.with_extension(format!("{}.tmp", std::process::id()));
    std::fs::write(&tmp, serde_json::to_vec(data).map_err(|e| e.to_string())?)
        .and_then(|_| std::fs::rename(&tmp, &path))
        .map_err(|e| e.to_string())
}
