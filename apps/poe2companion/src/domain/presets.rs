use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Kind {
    #[default]
    Stash,
    Command,
}

impl Kind {
    pub fn limit(self) -> usize {
        match self {
            Self::Stash => 10,
            Self::Command => 6,
        }
    }
    pub fn title(self) -> &'static str {
        match self {
            Self::Stash => "Stash searches",
            Self::Command => "Commands",
        }
    }
    pub fn shortcut(self) -> super::preferences::keys::Shortcut {
        use super::preferences::keys::Shortcut;
        match self {
            Self::Stash => Shortcut::Stash,
            Self::Command => Shortcut::Commands,
        }
    }
}

#[derive(Clone, Default, Debug, Eq, PartialEq, Serialize, Deserialize)]
pub struct Entry {
    pub name: String,
    pub text: String,
    #[serde(default)]
    pub key: Option<u8>,
}

pub const FUNCTION_KEYS: [u8; 7] = [5, 6, 7, 8, 10, 11, 12];

#[derive(Clone, Default, Debug, Eq, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Presets {
    pub stash: Vec<Entry>,
    pub commands: Vec<Entry>,
    pub stash_wheel: bool,
    pub command_wheel: bool,
}

impl Presets {
    pub fn entries(&self, kind: Kind) -> &[Entry] {
        match kind {
            Kind::Stash => &self.stash,
            Kind::Command => &self.commands,
        }
    }
    pub fn entries_mut(&mut self, kind: Kind) -> &mut Vec<Entry> {
        match kind {
            Kind::Stash => &mut self.stash,
            Kind::Command => &mut self.commands,
        }
    }
    pub fn wheel_enabled(&self, kind: Kind) -> bool {
        match kind {
            Kind::Stash => self.stash_wheel,
            Kind::Command => self.command_wheel,
        }
    }
    pub fn with_key(&self, key: u8) -> Option<(Kind, usize)> {
        [Kind::Stash, Kind::Command].into_iter().find_map(|kind| {
            self.entries(kind)
                .iter()
                .position(|e| e.key == Some(key))
                .map(|i| (kind, i))
        })
    }

    pub fn validate(&self) -> Result<(), String> {
        for kind in [Kind::Stash, Kind::Command] {
            let entries = self.entries(kind);
            if entries.len() > kind.limit() {
                return Err(format!(
                    "{} supports {} entries",
                    kind.title(),
                    kind.limit()
                ));
            }
            for (i, e) in entries.iter().enumerate() {
                if e.name.trim().is_empty()
                    || e.name.chars().count() > 48
                    || e.name.chars().any(char::is_control)
                {
                    return Err("Use a name of 1 to 48 characters".into());
                }
                if e.text.trim().is_empty()
                    || e.text.chars().count() > 256
                    || e.text.chars().any(char::is_control)
                {
                    return Err("Use a single line of 1 to 256 characters".into());
                }
                if let Some(key) = e.key
                    && (!FUNCTION_KEYS.contains(&key) || self.with_key(key) != Some((kind, i)))
                {
                    return Err(format!("F{key} is unavailable or already assigned"));
                }
            }
        }
        Ok(())
    }
}

pub(super) fn read<'de, D: serde::Deserializer<'de>>(data: D) -> Result<Presets, D::Error> {
    let value = serde_json::Value::deserialize(data)?;
    Ok(serde_json::from_value::<Presets>(value)
        .ok()
        .filter(|p| p.validate().is_ok())
        .unwrap_or_default())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn regexes_round_trip_literally_and_keys_are_unique_across_both_lists() {
        let mut p = Presets::default();
        let query = r#" "rare"|"item level: (6[0-9]|7[0-4])" "#;
        p.stash.push(Entry {
            name: "For sale".into(),
            text: query.into(),
            key: Some(5),
        });
        let p1: Presets = serde_json::from_slice(&serde_json::to_vec(&p).unwrap()).unwrap();
        assert_eq!(p1.entries(Kind::Stash)[0].text, query);
        p.commands.push(Entry {
            name: "Home".into(),
            text: "/hideout".into(),
            key: Some(5),
        });
        assert!(p.validate().is_err());
        p.commands[0].key = Some(9);
        assert!(p.validate().is_err());
        p.commands[0].key = Some(6);
        p.validate().unwrap();
        assert_eq!(p.with_key(6), Some((Kind::Command, 0)));
        p.commands[0].text.push('\n');
        assert!(p.validate().is_err());
    }
    #[test]
    fn malformed_shortcuts_cannot_claim_keys_or_reset_another_setting() {
        let p: super::super::preferences::Preferences =
            serde_json::from_str(r#"{"show_xp":true,"presets":{"commands":[{"key":9}]}}"#).unwrap();
        assert!(p.show_xp);
        assert_eq!(p.presets, Presets::default());
    }
}
