use crate::domain::presets::Presets;
use serde::{Deserialize, Serialize};

pub const F9: u32 = 0xffc6;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Shortcut {
    Evaluate,
    Inspect,
    Market,
    Notes,
    Stash,
    Commands,
    TradeSwitch,
    TradePrevious,
    TradeNext,
    TradeDiscard,
    TradeLocate,
    TradeFinish,
    TradeWait,
    TradeInvite,
    TradeVisit,
    TradeRequest,
    TradeGone,
}

impl Shortcut {
    pub const GENERAL: [Self; 6] = [
        Self::Evaluate,
        Self::Inspect,
        Self::Market,
        Self::Notes,
        Self::Stash,
        Self::Commands,
    ];
    pub const TRADE: [Self; 11] = [
        Self::TradeSwitch,
        Self::TradePrevious,
        Self::TradeNext,
        Self::TradeDiscard,
        Self::TradeLocate,
        Self::TradeFinish,
        Self::TradeWait,
        Self::TradeInvite,
        Self::TradeVisit,
        Self::TradeRequest,
        Self::TradeGone,
    ];
    fn all() -> impl Iterator<Item = Self> {
        Self::GENERAL.into_iter().chain(Self::TRADE)
    }
    pub fn title(self) -> &'static str {
        match self {
            Self::Evaluate => "Evaluate",
            Self::Inspect => "Inspect",
            Self::Market => "Market",
            Self::Notes => "Notes wheel",
            Self::Stash => "Stash wheel",
            Self::Commands => "Command wheel",
            Self::TradeSwitch => "Switch direction",
            Self::TradePrevious => "Previous offer",
            Self::TradeNext => "Next offer",
            Self::TradeDiscard => "Dismiss offer",
            Self::TradeLocate => "Locate stash item",
            Self::TradeFinish => "Mark done",
            Self::TradeWait => "Wait reply",
            Self::TradeInvite => "Invite",
            Self::TradeVisit => "Visit hideout",
            Self::TradeRequest => "Trade request",
            Self::TradeGone => "Sold reply",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Chord {
    pub symbol: u32,
    pub control: bool,
    pub alt: bool,
    pub shift: bool,
}

impl Chord {
    pub fn new(symbol: u32, control: bool, alt: bool, shift: bool) -> Self {
        // X11 grabs physical keypad keys independent of Num Lock. Normalize
        // the corresponding XKB navigation symbols on Wayland capture too.
        let symbol = match symbol {
            65..=90 => symbol + 32,
            0xff95..=0xff9f => [
                0xffb7, 0xffb4, 0xffb8, 0xffb6, 0xffb2, 0xffb9, 0xffb3, 0xffb1, 0xffb5, 0xffb0,
                0xffae,
            ][(symbol - 0xff95) as usize],
            _ => symbol,
        };
        Self {
            symbol,
            control,
            alt,
            shift,
        }
    }

    pub fn function(n: u8) -> Self {
        Self::new(0xffbd + u32::from(n), false, false, false)
    }

    pub fn label(self) -> String {
        let mut out = String::new();
        if self.control {
            out.push_str("Ctrl+");
        }
        if self.alt {
            out.push_str("Alt+");
        }
        if self.shift {
            out.push_str("Shift+");
        }
        match self.symbol {
            0xffb0..=0xffb9 => out.push_str(&format!("Num {}", self.symbol - 0xffb0)),
            0xffaa..=0xffaf => out.push_str(
                ["Num *", "Num +", "Num ,", "Num -", "Num .", "Num /"]
                    [(self.symbol - 0xffaa) as usize],
            ),
            32 => out.push_str("Space"),
            0xffbe..=0xffc9 => out.push_str(&format!("F{}", self.symbol - 0xffbd)),
            0xff51..=0xff54 => {
                out.push_str(["Left", "Up", "Right", "Down"][(self.symbol - 0xff51) as usize])
            }
            other => out.push((other as u8).to_ascii_uppercase() as char),
        }
        out
    }

    fn validate(self) -> Result<(), String> {
        match self.symbol {
            F9 => Err("F9 opens Settings".into()),
            0xffbe..=0xffc9 => Ok(()),
            0xffaa..=0xffb9 if self.control || self.alt => Ok(()),
            32 if self.shift || self.alt || self.control => Ok(()),
            97..=122 | 0xff51..=0xff54 if self.alt => Ok(()),
            97..=122 if self.control && !matches!(self.symbol, 97 | 99 | 118 | 120 | 121 | 122) => {
                Ok(())
            }
            _ => {
                Err("Use Ctrl/Alt + letter or keypad, Alt + arrow, modified Space or F key".into())
            }
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Keys {
    evaluate: Chord,
    inspect: Chord,
    market: Chord,
    notes: Chord,
    stash: Chord,
    commands: Chord,
    trade_switch: Chord,
    trade_previous: Chord,
    trade_next: Chord,
    trade_discard: Chord,
    trade_locate: Chord,
    trade_finish: Chord,
    trade_wait: Chord,
    trade_invite: Chord,
    trade_visit: Chord,
    trade_request: Chord,
    trade_gone: Chord,
}
impl Default for Keys {
    fn default() -> Self {
        let alt = |key: u8, shift| Chord::new(key.into(), false, true, shift);
        Self {
            evaluate: alt(b'e', false),
            inspect: alt(b'q', false),
            market: alt(b'm', false),
            notes: Chord::new(32, false, false, true),
            stash: alt(b'f', true),
            commands: alt(b'q', true),
            trade_switch: Chord::new(0xffb0, true, false, false),
            trade_previous: Chord::new(0xffb7, true, false, false),
            trade_next: Chord::new(0xffb4, true, false, false),
            trade_discard: Chord::new(0xffae, true, false, false),
            trade_locate: Chord::new(0xffb6, true, false, false),
            trade_finish: Chord::new(0xffaa, true, false, false),
            trade_wait: Chord::new(0xffb5, true, false, false),
            trade_invite: Chord::new(0xffb8, true, false, false),
            trade_visit: Chord::new(0xffaf, true, false, false),
            trade_request: Chord::new(0xffb9, true, false, false),
            trade_gone: Chord::new(0xffb3, true, false, false),
        }
    }
}
impl Keys {
    fn entry(&mut self, key: Shortcut) -> &mut Chord {
        match key {
            Shortcut::Evaluate => &mut self.evaluate,
            Shortcut::Inspect => &mut self.inspect,
            Shortcut::Market => &mut self.market,
            Shortcut::Notes => &mut self.notes,
            Shortcut::Stash => &mut self.stash,
            Shortcut::Commands => &mut self.commands,
            Shortcut::TradeSwitch => &mut self.trade_switch,
            Shortcut::TradePrevious => &mut self.trade_previous,
            Shortcut::TradeNext => &mut self.trade_next,
            Shortcut::TradeDiscard => &mut self.trade_discard,
            Shortcut::TradeLocate => &mut self.trade_locate,
            Shortcut::TradeFinish => &mut self.trade_finish,
            Shortcut::TradeWait => &mut self.trade_wait,
            Shortcut::TradeInvite => &mut self.trade_invite,
            Shortcut::TradeVisit => &mut self.trade_visit,
            Shortcut::TradeRequest => &mut self.trade_request,
            Shortcut::TradeGone => &mut self.trade_gone,
        }
    }
    pub fn get(mut self, key: Shortcut) -> Chord {
        *self.entry(key)
    }
    pub fn owner(self, chord: Chord) -> Option<Shortcut> {
        Shortcut::all().find(|&s| self.get(s) == chord)
    }
    pub fn assign(&mut self, key: Shortcut, chord: Chord, presets: &Presets) -> Result<(), String> {
        chord.validate()?;
        if let Some(other) = self.owner(chord)
            && other != key
        {
            return Err(format!(
                "{} is assigned to {}",
                chord.label(),
                other.title()
            ));
        }
        if let Some(n) = chord
            .symbol
            .checked_sub(0xffbd)
            .and_then(|n| u8::try_from(n).ok())
            && chord == Chord::function(n)
            && presets.with_key(n).is_some()
        {
            return Err(format!("F{n} is assigned to a preset"));
        }
        *self.entry(key) = chord;
        Ok(())
    }
    pub fn validate(mut self, presets: &Presets) -> Result<(), String> {
        for key in Shortcut::all() {
            self.assign(key, self.get(key), presets)?
        }
        Ok(())
    }
}
pub(super) fn read<'de, D: serde::Deserializer<'de>>(data: D) -> Result<Keys, D::Error> {
    let value = serde_json::Value::deserialize(data)?;
    Ok(serde_json::from_value::<Keys>(value)
        .ok()
        .filter(|k| k.validate(&Presets::default()).is_ok())
        .unwrap_or_default())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::presets::Entry;
    #[test]
    fn trade_keys_upgrade_old_profiles_and_respect_num_lock_and_conflicts() {
        let mut keys: Keys = serde_json::from_str("{}").unwrap();
        keys.validate(&Presets::default()).unwrap();
        let keypad = |symbol| Chord::new(symbol, true, false, false);
        assert_eq!(keys.owner(keypad(0xff95)), Some(Shortcut::TradePrevious));
        assert_eq!(keys.owner(keypad(0xff9f)), Some(Shortcut::TradeDiscard));
        assert_eq!(keys.get(Shortcut::TradeFinish).label(), "Ctrl+Num *");
        assert_eq!(keys.get(Shortcut::TradeInvite).label(), "Ctrl+Num 8");
        assert!(
            keys.assign(Shortcut::Evaluate, keypad(0xff97), &Presets::default())
                .is_err()
        );
        assert!(
            keys.assign(
                Shortcut::TradeRequest,
                keys.get(Shortcut::Market),
                &Presets::default()
            )
            .is_err()
        );
        keys.assign(Shortcut::TradeNext, Chord::function(4), &Presets::default())
            .unwrap();
        assert_eq!(keys.owner(Chord::function(4)), Some(Shortcut::TradeNext));
    }
    #[test]
    fn capture_normalizes_shift_and_keeps_typing_escape_and_settings_free() {
        let mut keys = Keys::default();
        let presets = Presets::default();
        assert_eq!(
            keys.owner(Chord::new(81, false, true, true)),
            Some(Shortcut::Commands)
        );
        for chord in [
            Chord::function(9),
            Chord::new(97, false, false, false),
            Chord::new(118, true, false, false),
            Chord::new(0xff1b, false, true, false),
            keys.get(Shortcut::Inspect),
        ] {
            assert!(keys.assign(Shortcut::Evaluate, chord, &presets).is_err());
        }
        assert_eq!(keys, Keys::default());
        keys.assign(Shortcut::Evaluate, Chord::function(2), &presets)
            .unwrap();
        assert_eq!(keys.get(Shortcut::Evaluate).label(), "F2");
        assert_eq!(keys.owner(Keys::default().get(Shortcut::Evaluate)), None);
    }
    #[test]
    fn invalid_config_cant_reset_other_preferences_or_shadow_direct_bindings() {
        let p: super::super::Preferences =
            serde_json::from_str(r#"{"show_xp":true,"keys":{"notes":"invalid"}}"#).unwrap();
        assert!(p.show_xp);
        assert_eq!(p.keys, Keys::default());
        let mut keys = Keys::default();
        let mut presets = Presets::default();
        presets.stash.push(Entry {
            name: "Test".into(),
            text: "ring".into(),
            key: Some(5),
        });
        assert!(
            keys.assign(Shortcut::Market, Chord::function(5), &presets)
                .is_err()
        );
        keys.assign(
            Shortcut::Market,
            Chord::new(0xffc2, false, true, false),
            &presets,
        )
        .unwrap();
        assert_eq!(keys.get(Shortcut::Market).label(), "Alt+F5");
        assert_eq!(
            keys,
            serde_json::from_str(&serde_json::to_string(&keys).unwrap()).unwrap()
        );
    }
}
