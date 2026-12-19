use crate::domain::offers::ledger::FinishedTrade;
use retinue_protocol::poe2::{AreaProgress, SessionActivity, SessionProgress};
use retinue_render::{
    Key,
    painter::{CachedFont, TextLine, css_rgba as rgba},
};
use retinue_ui::{
    Rect,
    drawing::{PixelLayers, text::text_width},
};
use std::collections::VecDeque;
use std::rc::Rc;
use std::sync::Arc;
use std::time::{Duration, Instant};

use crate::{Observation, Sample};

/// A receipt belongs to the sample that was acknowledged, not necessarily
/// the character the observer is reading when the socket reply arrives.
pub(super) struct Receipt {
    process: (u32, u64),
    name: String,
    league: Option<String>,
    level: u8,
    progress: SessionProgress,
    activity: Option<Arc<SessionActivity>>,
}

fn league(snapshot: &retinue_poe2::reader::Snapshot) -> Option<&str> {
    Some(snapshot.social.as_ref()?.local.as_ref()?.league.as_str())
}

impl Receipt {
    pub fn new(sample: &Sample, mut progress: SessionProgress) -> Option<Self> {
        let process = sample.observation.process.as_ref()?;
        let snapshot = sample.observation.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        Some(Self {
            process: (process.pid, process.started),
            name: player.name.clone(),
            league: league(snapshot).map(str::to_owned),
            level: player.level,
            activity: progress.activity.take().map(Arc::new),
            progress,
        })
    }

    fn age_seconds(&self, current: &Observation, now: u64) -> Option<u64> {
        let process = current.process.as_ref()?;
        let snapshot = current.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        if self.process != (process.pid, process.started)
            || self.name != player.name
            || self.level != player.level
            || self.league.as_deref() != league(snapshot)
            || snapshot.scene != "in_game"
        {
            return None;
        }
        let age = now.checked_sub(self.progress.observed_at?)?;
        (age <= 60_000).then_some(age / 1000)
    }

    fn pace(&self, player: &retinue_poe2::reader::Player) -> Option<Line> {
        if player.experience.is_none() || player.level >= 100 || self.progress.net_xp.is_none() {
            return None;
        }
        Some(Line {
            rate: self.progress.xp_per_hour,
            minutes: self.progress.eta_seconds.map(|s| s.div_ceil(60)),
        })
    }

    fn passive_player<'a>(
        &self,
        current: &'a Observation,
        now: u64,
    ) -> Option<(&'a retinue_poe2::reader::Player, u64)> {
        let age = self.age_seconds(current, now)?;
        let snapshot = current.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        if player.life == Some(0) || snapshot.panels.values().any(|v| *v == Some(true)) {
            return None;
        }
        Some((player, age))
    }

    pub fn line(&self, current: &Observation, now: u64) -> Option<Line> {
        self.pace(self.passive_player(current, now)?.0)
    }

    fn session(&self, player: &retinue_poe2::reader::Player, age: u64) -> Totals {
        let p = &self.progress;
        Totals {
            seconds: p.elapsed_seconds.map(|s| s.saturating_add(age)),
            xp: player.experience.and(p.net_xp),
            gold: player.gold.and(p.net_gold),
            deaths: p.deaths,
        }
    }

    pub fn mini(&self, current: &Observation, now: u64) -> Option<Totals> {
        let (player, age) = self.passive_player(current, now)?;
        Some(self.session(player, age))
    }

    pub fn passive_recap(&self, current: &Observation, now: u64) -> Option<Recap> {
        self.passive_player(current, now)?;
        self.recap(current, now)
    }

    pub fn recap(&self, current: &Observation, now: u64) -> Option<Recap> {
        let age = self.age_seconds(current, now)?;
        let snapshot = current.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        let totals = |elapsed: Option<u64>, xp, gold, deaths| Totals {
            seconds: elapsed.map(|s| s.saturating_add(age)),
            xp: player.experience.and(xp),
            gold: player.gold.and(gold),
            deaths,
        };
        let p = &self.progress;
        let area = p.area.as_ref().and_then(|a| {
            let current = snapshot.area.as_ref()?;
            (a.change_key == Some(current.change_key)
                && a.name.as_deref().is_none_or(|name| name == current.name)
                && a.in_town.is_none_or(|town| town == current.in_town))
            .then(|| {
                (
                    current.name.clone(),
                    totals(a.elapsed_seconds, a.net_xp, a.net_gold, a.deaths),
                )
            })
        });
        Some(Recap {
            session: self.session(player, age),
            active_time: area
                .as_ref()
                .and_then(|_| p.area.as_ref()?.in_town.map(|town| (town, age))),
            activity: self.activity.clone(),
            area,
            pace: self.pace(player),
        })
    }
}

#[derive(Debug, PartialEq)]
pub(super) enum Mini {
    Summary(Totals),
    Areas(Arc<SessionActivity>),
    Trades(Arc<VecDeque<FinishedTrade>>),
}

#[derive(Default, Clone, Copy)]
enum MiniPage {
    #[default]
    Summary,
    Areas,
    Trades,
}

#[derive(Default)]
pub(super) struct MiniCycle {
    since: Option<Instant>,
    current: MiniPage,
}

impl MiniCycle {
    pub fn page(
        &mut self,
        now: Instant,
        totals: Totals,
        receipt: &Receipt,
        finished: Option<&Arc<VecDeque<FinishedTrade>>>,
    ) -> Mini {
        let areas = receipt.activity.as_ref().filter(|a| !a.recent.is_empty());
        let trades = finished.filter(|t| !t.is_empty());
        let since = self.since.get_or_insert(now);
        if now.saturating_duration_since(*since) >= Duration::from_secs(15) {
            *since = now;
            self.current = match self.current {
                MiniPage::Summary if areas.is_some() => MiniPage::Areas,
                MiniPage::Summary | MiniPage::Areas if trades.is_some() => MiniPage::Trades,
                _ => MiniPage::Summary,
            };
        }
        match (self.current, areas, trades) {
            (MiniPage::Summary, _, _) => Mini::Summary(totals),
            (MiniPage::Areas, Some(a), _) => Mini::Areas(a.clone()),
            (MiniPage::Trades, _, Some(t)) => Mini::Trades(t.clone()),
            _ => {
                *since = now;
                self.current = MiniPage::Summary;
                Mini::Summary(totals)
            }
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub(super) struct Totals {
    pub seconds: Option<u64>,
    pub xp: Option<i64>,
    pub gold: Option<i64>,
    pub deaths: Option<u64>,
}

#[derive(PartialEq, Debug)]
pub(super) struct Recap {
    pub activity: Option<Arc<SessionActivity>>,
    active_time: Option<(bool, u64)>,
    pub session: Totals,
    pub area: Option<(String, Totals)>,
    pub pace: Option<Line>,
}

impl Recap {
    pub fn time_in(&self, town: bool) -> Option<u64> {
        let activity = self.activity.as_ref()?;
        let base = if town {
            activity.town_seconds?
        } else {
            activity.field_seconds?
        };
        Some(
            base.saturating_add(
                self.active_time
                    .filter(|(active, _)| *active == town)
                    .map_or(0, |(_, age)| age),
            ),
        )
    }
    pub fn preview() -> Self {
        Self {
            active_time: None,
            activity: Some(Arc::new(SessionActivity {
                town_seconds: Some(480),
                field_seconds: Some(2280),
                completed: Some(5),
                recent: [
                    ("The Dreadnought", 478, 218423, 471, 1),
                    ("The Spires of Deshar", 523, 327473, 1323, 0),
                    ("Ardura Caravan", 480, 0, -740, 0),
                    ("Deshar", 536, 479363, 2121, 0),
                    ("The Path of Mourning", 380, 278624, 1100, 0),
                ]
                .into_iter()
                .map(|(name, seconds, xp, gold, deaths)| AreaProgress {
                    name: Some(name.into()),
                    elapsed_seconds: Some(seconds),
                    net_xp: Some(xp),
                    net_gold: Some(gold),
                    deaths: Some(deaths),
                    ..Default::default()
                })
                .collect(),
            })),
            session: Totals {
                seconds: Some(2836),
                xp: Some(1477083),
                gold: Some(4150),
                deaths: Some(1),
            },
            area: Some((
                "The Lost City".into(),
                Totals {
                    seconds: Some(363),
                    xp: Some(173200),
                    gold: Some(-125),
                    deaths: Some(0),
                },
            )),
            pace: Some(Line::preview()),
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(super) struct Line {
    rate: Option<u64>,
    minutes: Option<u64>,
}

impl Line {
    pub fn preview() -> Self {
        Self {
            rate: Some(1_875_000),
            minutes: Some(13),
        }
    }
    pub fn label(self) -> String {
        let mut label = match self.rate {
            None => return "XP/h  ...".into(),
            Some(n) if n >= 1_000_000 => format!("{:.2}M XP/h", n as f64 / 1_000_000.),
            Some(n) if n >= 10_000 => format!("{:.1}k XP/h", n as f64 / 1000.),
            Some(n) => format!("{n} XP/h"),
        };
        if let Some(m) = self.minutes {
            label.push_str(&if m >= 60 {
                format!("   Level in {}h {:02}m", m / 60, m % 60)
            } else {
                format!("   Level in {m}m")
            });
        }
        label
    }

    pub fn draw(
        self,
        layers: &mut PixelLayers,
        size: (u32, u32),
        scale: f32,
        font: &Rc<CachedFont>,
    ) -> Rect {
        let text = self.label();
        let em = 12. * scale;
        let pad = (8. * scale).round() as u32;
        let height = (21. * scale).round() as u32;
        let width = (text_width(font, &text, em).ceil() as u32 + 2 * pad).min(size.0);
        let rect = Rect {
            x: (size.0 - width) / 2,
            y: size.1.saturating_sub(height + (18. * scale).round() as u32),
            width,
            height,
        };
        layers.section(Key::new("poe.progress", 0), rect);
        layers.fill(rect, (3. * scale).round() as u32, rgba(12, 11, 8, 185));
        layers.draw_text_vertically_centered(
            font,
            TextLine::new(rect.x + pad, rect.y, height),
            em,
            &text,
            rgba(237, 218, 181, 255),
        );
        rect
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_poe2::{
        process::Process,
        reader::{Player, Snapshot},
    };

    fn example() -> (Receipt, Observation) {
        let process = Process {
            pid: 1,
            started: 20,
            executable: "game".into(),
            image_base: 0,
        };
        let snapshot = Snapshot {
            scene: "in_game".into(),
            player: Some(Player {
                name: "Example".into(),
                class: None,
                level: 2,
                experience: Some(600),
                life: Some(20),
                gold: None,
            }),
            ..Default::default()
        };
        let sample = Sample {
            stream: "test".into(),
            sequence: 1,
            observed_at: 1000,
            observation: Observation::from_result(Ok(Some((process, snapshot)))),
        };
        let receipt = Receipt::new(
            &sample,
            SessionProgress {
                observed_at: Some(1000),
                net_xp: Some(200),
                elapsed_seconds: Some(60),
                area: Some(retinue_protocol::poe2::AreaProgress {
                    change_key: Some(3),
                    name: Some("Deshar".into()),
                    in_town: Some(false),
                    elapsed_seconds: Some(12),
                    ..Default::default()
                }),
                activity: Some(SessionActivity {
                    town_seconds: Some(15),
                    field_seconds: Some(35),
                    ..Default::default()
                }),
                xp_per_hour: Some(12500),
                eta_seconds: Some(3601),
                ..Default::default()
            },
        )
        .unwrap();
        (receipt, sample.observation)
    }

    #[test]
    fn mini_rotates_only_available_pages_and_drops_cleared_history() {
        use crate::presentation::offers::{Action, Inbox};
        let (mut receipt, _) = example();
        let mut cycle = MiniCycle::default();
        let start = Instant::now();
        let mut inbox = Inbox::preview();
        let at = |cycle: &mut MiniCycle, seconds, receipt: &Receipt, inbox: &Inbox| {
            cycle.page(
                start + Duration::from_secs(seconds),
                Totals::default(),
                receipt,
                inbox.finished.as_ref(),
            )
        };
        assert!(matches!(
            at(&mut cycle, 0, &receipt, &inbox),
            Mini::Summary(_)
        ));
        let id = inbox.latest().unwrap().id;
        inbox.act(Action::Dismiss(id));
        assert!(matches!(
            at(&mut cycle, 15, &receipt, &inbox),
            Mini::Summary(_)
        ));
        let id = inbox.latest().unwrap().id;
        inbox.act(Action::Finish(id));
        assert!(matches!(
            at(&mut cycle, 29, &receipt, &inbox),
            Mini::Summary(_)
        ));
        assert!(matches!(
            at(&mut cycle, 30, &receipt, &inbox),
            Mini::Trades(_)
        ));
        receipt.activity = Recap::preview().activity;
        assert!(matches!(
            at(&mut cycle, 31, &receipt, &inbox),
            Mini::Trades(_)
        ));
        assert!(matches!(
            at(&mut cycle, 45, &receipt, &inbox),
            Mini::Summary(_)
        ));
        assert!(matches!(
            at(&mut cycle, 60, &receipt, &inbox),
            Mini::Areas(_)
        ));
        assert!(matches!(
            at(&mut cycle, 75, &receipt, &inbox),
            Mini::Trades(_)
        ));
        inbox.act(Action::ClearHistory);
        assert!(matches!(
            at(&mut cycle, 76, &receipt, &inbox),
            Mini::Summary(_)
        ));
        assert!(matches!(
            at(&mut cycle, 91, &receipt, &inbox),
            Mini::Areas(_)
        ));
        assert!(matches!(
            at(&mut cycle, 106, &receipt, &inbox),
            Mini::Summary(_)
        ));
    }

    #[test]
    fn receipts_are_scoped_to_fresh_unobscured_gameplay() {
        let (receipt, mut current) = example();
        assert_eq!(
            receipt.line(&current, 1001).unwrap().label(),
            "12.5k XP/h   Level in 1h 01m"
        );
        assert_eq!(receipt.mini(&current, 3300).unwrap().seconds, Some(62));
        assert_eq!(receipt.mini(&current, 61001), None);
        assert_eq!(receipt.line(&current, 999), None);
        assert_eq!(receipt.line(&current, 61001), None);
        current
            .snapshot
            .as_mut()
            .unwrap()
            .panels
            .insert("inventory".into(), Some(true));
        assert_eq!(receipt.line(&current, 1001), None);
        let recap = receipt.recap(&current, 3300).unwrap();
        assert_eq!(recap.session.seconds, Some(62));
        assert_eq!(recap.area, None);
        assert_eq!(recap.time_in(false), Some(35));
        assert_eq!(receipt.mini(&current, 3300), None);
        current.snapshot.as_mut().unwrap().area = Some(retinue_poe2::reader::Area {
            change_key: 3,
            name: "Deshar".into(),
            in_town: false,
        });
        let timed = receipt.recap(&current, 3300).unwrap();
        assert_eq!(timed.time_in(false), Some(37));
        assert_eq!(timed.time_in(true), Some(15));
        assert_eq!(
            receipt
                .recap(&current, 3300)
                .unwrap()
                .area
                .unwrap()
                .1
                .seconds,
            Some(14)
        );
        current
            .snapshot
            .as_mut()
            .unwrap()
            .area
            .as_mut()
            .unwrap()
            .change_key = 4;
        assert_eq!(receipt.recap(&current, 3300).unwrap().area, None);
        assert_eq!(receipt.recap(&current, 61001), None);
        current.snapshot.as_mut().unwrap().panels.clear();
        current
            .snapshot
            .as_mut()
            .unwrap()
            .player
            .as_mut()
            .unwrap()
            .name = "Other".into();
        assert_eq!(receipt.line(&current, 1001), None);
    }
}
