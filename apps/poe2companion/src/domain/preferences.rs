use retinue_client::paths::{Base, Game, Paths, create_private_dir_all};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::PathBuf;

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

#[derive(Deserialize, Serialize)]
#[serde(default)]
pub(crate) struct Preferences {
    pub(crate) league: String,
    pub(crate) scale: f32,
    pub(crate) status: String,
    pub(crate) show_xp: bool,
    pub(crate) corner_button: bool,
    pub(crate) waystone_warnings: Warnings,
}
impl Default for Preferences {
    fn default() -> Self {
        Self {
            league: String::new(),
            scale: 1.0,
            status: "securable".into(),
            show_xp: false,
            corner_button: false,
            waystone_warnings: Warnings::new(),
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
        let mut preferences = std::fs::read(Self::path())
            .ok()
            .and_then(|b| serde_json::from_slice::<Self>(&b).ok())
            .unwrap_or_default();
        if !preferences.scale.is_finite() {
            preferences.scale = 1.0;
        }
        preferences.scale = preferences.scale.clamp(0.75, 2.0);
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
