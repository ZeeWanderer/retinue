use super::{Preferences, keys::Shortcut};
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub(crate) enum Tip {
    Inventory,
    Waystone,
    Market,
    Price,
    Dps,
}

impl Tip {
    pub fn shortcut(self) -> Shortcut {
        match self {
            Self::Inventory | Self::Price => Shortcut::Evaluate,
            Self::Waystone | Self::Dps => Shortcut::Inspect,
            Self::Market => Shortcut::Market,
        }
    }
}

#[derive(Default, Deserialize, Serialize)]
#[serde(default)]
pub(crate) struct Completed {
    pub inventory: bool,
    pub waystone: bool,
    pub market: bool,
    pub price: bool,
    pub dps: bool,
}

impl Completed {
    fn mark(&mut self, tip: Tip) -> bool {
        let flag = match tip {
            Tip::Inventory => &mut self.inventory,
            Tip::Waystone => &mut self.waystone,
            Tip::Market => &mut self.market,
            Tip::Price => &mut self.price,
            Tip::Dps => &mut self.dps,
        };
        !std::mem::replace(flag, true)
    }
}

impl Preferences {
    pub fn complete_tips(&mut self, tips: &[Tip]) -> bool {
        let Some(done) = self.tips.as_mut() else {
            return false;
        };
        let mut changed = false;
        for &tip in tips {
            changed |= done.mark(tip);
        }
        if done.inventory && done.waystone && done.market && done.price && done.dps {
            self.tips = None;
        }
        changed
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::ErrorKind;

    #[test]
    fn only_new_installs_get_tips_and_completion_survives_reload() {
        assert!(Preferences::read(Ok(b"{}".to_vec())).tips.is_none());
        assert!(Preferences::read(Ok(b"{".to_vec())).tips.is_none());
        assert!(
            Preferences::read(Err(ErrorKind::PermissionDenied.into()))
                .tips
                .is_none()
        );
        let mut p = Preferences::read(Err(ErrorKind::NotFound.into()));
        assert!(p.complete_tips(&[Tip::Price]));
        assert!(!p.complete_tips(&[Tip::Price]));
        let mut p = Preferences::read(Ok(serde_json::to_vec(&p).unwrap()));
        assert!(p.tips.as_ref().unwrap().price);
        assert!(!p.tips.as_ref().unwrap().inventory);
        assert!(p.complete_tips(&[Tip::Inventory, Tip::Price]));
        assert!(p.complete_tips(&[Tip::Waystone, Tip::Dps, Tip::Market]));
        assert!(p.tips.is_none());
    }
}
