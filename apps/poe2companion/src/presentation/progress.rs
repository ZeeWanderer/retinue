use retinue_protocol::poe2::SessionProgress;
use retinue_render::{
    Key,
    painter::{CachedFont, TextLine, css_rgba as rgba},
};
use retinue_ui::{
    Rect,
    drawing::{PixelLayers, text::text_width},
};
use std::rc::Rc;

use crate::{Observation, Sample};

/// A receipt belongs to the sample that was acknowledged, not necessarily
/// the character the observer is reading when the socket reply arrives.
pub(super) struct Receipt {
    process: (u32, u64),
    name: String,
    league: Option<String>,
    level: u8,
    progress: SessionProgress,
}

fn league(snapshot: &retinue_poe2::reader::Snapshot) -> Option<&str> {
    Some(snapshot.social.as_ref()?.local.as_ref()?.league.as_str())
}

impl Receipt {
    pub fn new(sample: &Sample, progress: SessionProgress) -> Option<Self> {
        let process = sample.observation.process.as_ref()?;
        let snapshot = sample.observation.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        Some(Self {
            process: (process.pid, process.started),
            name: player.name.clone(),
            league: league(snapshot).map(str::to_owned),
            level: player.level,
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

    pub fn line(&self, current: &Observation, now: u64) -> Option<Line> {
        self.age_seconds(current, now)?;
        let snapshot = current.snapshot.as_ref()?;
        let player = snapshot.player.as_ref()?;
        if player.life == Some(0) || snapshot.panels.values().any(|v| *v == Some(true)) {
            return None;
        }
        self.pace(player)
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
            (a.change_key == Some(current.change_key)).then(|| {
                (
                    current.name.clone(),
                    totals(a.elapsed_seconds, a.net_xp, a.net_gold, a.deaths),
                )
            })
        });
        Some(Recap {
            session: totals(p.elapsed_seconds, p.net_xp, p.net_gold, p.deaths),
            area,
            pace: self.pace(player),
        })
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub(super) struct Totals {
    pub seconds: Option<u64>,
    pub xp: Option<i64>,
    pub gold: Option<i64>,
    pub deaths: Option<u64>,
}

#[derive(PartialEq, Eq, Debug)]
pub(super) struct Recap {
    pub session: Totals,
    pub area: Option<(String, Totals)>,
    pub pace: Option<Line>,
}

impl Recap {
    pub fn preview() -> Self {
        Self {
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

    #[test]
    fn receipts_are_scoped_to_fresh_unobscured_gameplay() {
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
                    elapsed_seconds: Some(12),
                    ..Default::default()
                }),
                xp_per_hour: Some(12500),
                eta_seconds: Some(3601),
                ..Default::default()
            },
        )
        .unwrap();
        let mut current = sample.observation;
        assert_eq!(
            receipt.line(&current, 1001).unwrap().label(),
            "12.5k XP/h   Level in 1h 01m"
        );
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
        current.snapshot.as_mut().unwrap().area = Some(retinue_poe2::reader::Area {
            change_key: 3,
            name: "Deshar".into(),
            in_town: false,
        });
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
