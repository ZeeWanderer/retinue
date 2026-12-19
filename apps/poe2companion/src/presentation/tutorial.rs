use crate::domain::preferences::{
    keys::{Chord, Keys},
    tips::{Completed, Tip},
};
use retinue_poe2::reader::Snapshot;
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Hint {
    pub kind: Tip,
    pub chord: Chord,
}

impl Hint {
    pub fn new(kind: Tip, keys: Keys) -> Self {
        Self {
            kind,
            chord: keys.get(kind.shortcut()),
        }
    }
}

#[derive(Default)]
struct Trigger {
    eligible: bool,
    ready_at: Option<Instant>,
    shown: u8,
    last_shown: Option<Instant>,
}

impl Trigger {
    // Cooldown is checked on entry, not while the same inventory stays open.
    fn update(&mut self, now: Instant, eligible: bool, tip: Tip) -> bool {
        if eligible != self.eligible {
            self.eligible = eligible;
            let (delay, limit) = match tip {
                Tip::Inventory | Tip::Waystone => (0, 2),
                Tip::Market => (2, 1),
                Tip::Price => (10, 1),
                Tip::Dps => (60, 1),
            };
            let cooled = self
                .last_shown
                .is_none_or(|last| now.duration_since(last) >= Duration::from_secs(45));
            self.ready_at = (eligible && cooled && self.shown < limit)
                .then(|| now + Duration::from_secs(delay));
        }
        self.ready_at.is_some_and(|at| at <= now)
    }

    fn start(&mut self, now: Instant) {
        self.shown += 1;
        self.last_shown = Some(now);
        self.ready_at = None;
    }
}

#[derive(Default)]
pub(super) struct Tutorial {
    triggers: [Trigger; 5],
    active: Option<(Tip, Instant)>,
    inventory_seen: bool,
    waystone: bool,
    searches: u8,
    recent_search: Option<Instant>,
}

impl Tutorial {
    pub fn searched(&mut self, now: Instant) {
        self.searches = self.searches.saturating_add(1);
        self.recent_search = Some(now);
    }

    pub fn evaluated(&mut self, category: Option<&str>) {
        self.waystone = category == Some("map.waystone");
    }

    pub fn update(
        &mut self,
        now: Instant,
        snapshot: Option<&Snapshot>,
        done: &Completed,
        visible: bool,
    ) -> Option<Tip> {
        let game = snapshot.filter(|s| {
            s.scene == "in_game"
                && s.player.as_ref().is_some_and(|p| p.life != Some(0))
                && s.panels.get("inventory").is_some_and(Option::is_some)
        });
        let open = |key: &str| game.is_some_and(|s| s.panels.get(key) == Some(&Some(true)));
        let inventory = open("inventory");
        let storage = inventory || open("stash");
        self.inventory_seen |= storage;
        // Retinue has no Atlas signal. Only offer the Waystone action for a
        // confirmed Evaluate item, and never carry it across inventory closes.
        self.waystone &= inventory;
        let level = game.and_then(|s| s.player.as_ref()).map_or(0, |p| p.level);
        let town = !storage
            && game
                .and_then(|s| s.area.as_ref())
                .is_some_and(|a| a.in_town);
        let available = visible
            && game.is_some_and(|s| {
                !s.panels.iter().any(|(key, open)| {
                    *open == Some(true) && !matches!(key.as_str(), "inventory" | "stash")
                })
            });
        let recent = self
            .recent_search
            .is_some_and(|at| now.duration_since(at) < Duration::from_secs(30));
        let eligible = [
            (Tip::Inventory, !done.inventory && level >= 10 && storage),
            (Tip::Waystone, !done.waystone && self.waystone),
            (Tip::Market, !done.market && self.searches >= 2 && recent),
            (
                Tip::Price,
                !done.price && town && level >= 10 && !self.inventory_seen,
            ),
            (Tip::Dps, !done.dps && town && (10..=64).contains(&level)),
        ];
        let mut next = None;
        for ((kind, condition), trigger) in eligible.into_iter().zip(&mut self.triggers) {
            let enabled = available && condition;
            if trigger.update(now, enabled, kind) && next.is_none() {
                next = Some((kind, trigger));
            }
            if let Some((active, since)) = self.active
                && active == kind
            {
                let expired = matches!(kind, Tip::Price | Tip::Dps)
                    && now.duration_since(since) >= Duration::from_secs(12);
                if !enabled || expired {
                    self.active = None;
                }
            }
        }
        if self.active.is_none()
            && let Some((kind, trigger)) = next
        {
            trigger.start(now);
            self.active = Some((kind, now));
        }
        self.active.map(|(tip, _)| tip)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_poe2::reader::{Area, Player};

    fn town() -> Snapshot {
        Snapshot {
            scene: "in_game".into(),
            player: Some(Player {
                name: "Test".into(),
                level: 10,
                class: None,
                life: Some(10),
                experience: None,
                gold: None,
            }),
            area: Some(Area {
                name: "Town".into(),
                in_town: true,
                change_key: 1,
            }),
            panels: [
                ("inventory".into(), Some(false)),
                ("stash".into(), Some(false)),
            ]
            .into(),
            ..Default::default()
        }
    }

    #[test]
    fn inventory_needs_a_new_opportunity_after_cooldown() {
        let mut t = Tutorial::default();
        let mut s = town();
        let start = Instant::now();
        let mut update = |seconds, open| {
            s.panels.insert("inventory".into(), Some(open));
            t.update(
                start + Duration::from_secs(seconds),
                Some(&s),
                &Completed::default(),
                true,
            )
        };
        assert_eq!(update(0, true), Some(Tip::Inventory));
        assert_eq!(update(1, false), None);
        assert_eq!(update(2, true), None);
        assert_eq!(update(49, true), None);
        assert_eq!(update(50, false), None);
        assert_eq!(update(51, true), Some(Tip::Inventory));
        assert_eq!(update(53, false), None);
        assert_eq!(update(99, true), None);
    }

    #[test]
    fn town_hints_wait_for_uninterrupted_visibility_and_time_out() {
        let mut t = Tutorial::default();
        let mut s = town();
        let start = Instant::now();
        let mut update = |seconds, snapshot: Option<&Snapshot>, visible| {
            t.update(
                start + Duration::from_secs(seconds),
                snapshot,
                &Completed::default(),
                visible,
            )
        };
        assert_eq!(update(0, Some(&s), true), None);
        assert_eq!(update(10, None, true), None);
        s.panels.insert("inventory".into(), None);
        assert_eq!(update(20, Some(&s), true), None);
        s.panels.insert("inventory".into(), Some(false));
        assert_eq!(update(30, Some(&s), false), None);
        assert_eq!(update(40, Some(&s), true), None);
        assert_eq!(update(49, Some(&s), true), None);
        assert_eq!(update(50, Some(&s), true), Some(Tip::Price));
        assert_eq!(update(62, Some(&s), true), None);
        assert_eq!(update(100, Some(&s), true), Some(Tip::Dps));
        assert_eq!(update(112, Some(&s), true), None);
    }

    #[test]
    fn inspect_only_follows_a_confirmed_waystone_in_the_same_inventory() {
        let mut t = Tutorial::default();
        let mut s = town();
        let done = Completed {
            inventory: true,
            ..Default::default()
        };
        let now = Instant::now();
        s.panels.insert("inventory".into(), Some(true));
        t.evaluated(Some("armour.chest"));
        assert_eq!(t.update(now, Some(&s), &done, true), None);
        t.evaluated(Some("map.waystone"));
        assert_eq!(t.update(now, Some(&s), &done, false), None);
        assert_eq!(t.update(now, Some(&s), &done, true), Some(Tip::Waystone));
        s.panels.insert("inventory".into(), Some(false));
        assert_eq!(t.update(now, Some(&s), &done, true), None);
        s.panels.insert("inventory".into(), Some(true));
        assert_eq!(
            t.update(now + Duration::from_secs(60), Some(&s), &done, true),
            None
        );
    }

    #[test]
    fn market_requires_two_recently_completed_searches_and_a_quiet_window() {
        let mut t = Tutorial::default();
        let s = town();
        let mut done = Completed::default();
        let now = Instant::now();
        let at = |sec| now + Duration::from_secs(sec);
        t.searched(now);
        assert_eq!(t.update(at(0), Some(&s), &done, true), None);
        assert_eq!(t.update(at(2), Some(&s), &done, true), None);
        t.searched(at(3));
        assert_eq!(t.update(at(3), Some(&s), &done, false), None);
        assert_eq!(t.update(at(4), Some(&s), &done, true), None);
        assert_eq!(t.update(at(5), Some(&s), &done, true), None);
        assert_eq!(t.update(at(6), Some(&s), &done, true), Some(Tip::Market));
        done.market = true;
        assert_eq!(t.update(at(7), Some(&s), &done, true), None);
        let mut stale = Tutorial::default();
        stale.searched(now);
        stale.searched(now);
        assert_eq!(
            stale.update(at(29), Some(&s), &Completed::default(), true),
            None
        );
        assert_eq!(
            stale.update(at(31), Some(&s), &Completed::default(), true),
            None
        );
    }

    #[test]
    fn hints_show_the_current_key_binding() {
        let mut keys = Keys::default();
        let key = Chord::new(0xffb1, true, true, true);
        keys.assign(Tip::Inventory.shortcut(), key, &Default::default())
            .unwrap();
        for kind in [Tip::Inventory, Tip::Price] {
            assert_eq!(Hint::new(kind, keys).chord, key);
        }
    }
}
