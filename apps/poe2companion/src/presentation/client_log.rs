use super::offers::Inbox;
use crate::domain::{
    client_log::{
        Batch, Interest, Source, State,
        area::{Area, Change},
    },
    offers::audio::Cue,
    preferences::AfkRecap,
};
use std::time::{Duration, Instant};
use tokio::sync::{mpsc, watch};

#[derive(Default)]
pub(crate) struct Feed {
    pub mode: AfkRecap,
    pub area_log: bool,
    generated: Option<Area>,
    source: Option<(u32, u64, String)>,
    interest: Interest,
    epoch: u64,
    area: Option<u32>,
    state: Option<State>,
    away: bool,
    closing: Option<Instant>,
}

impl Feed {
    pub fn sync(
        &mut self,
        observation: Option<&crate::Observation>,
        inbox: &mut Inbox,
        tx: &watch::Sender<Option<Source>>,
    ) -> bool {
        let interest = Interest {
            offers: inbox.options.enabled,
            afk: self.mode != AfkRecap::Off,
            area: self.area_log,
        };
        let active = observation
            .filter(|_| interest.afk || interest.offers || interest.area)
            .and_then(|o| {
                let process = o.process.as_ref()?;
                let snapshot = o.snapshot.as_ref()?;
                if matches!(snapshot.scene.as_str(), "login" | "select_character") {
                    return None;
                }
                Some((process, snapshot))
            });
        let Some((process, snapshot)) = active else {
            return self.stop(inbox, tx);
        };
        let same = self.source.as_ref().is_some_and(|(pid, started, name)| {
            *pid == process.pid
                && *started == process.started
                && snapshot.player.as_ref().is_none_or(|p| p.name == *name)
        });
        if !same {
            let Some(player) = &snapshot.player else {
                return self.stop(inbox, tx);
            };
            self.source = Some((process.pid, process.started, player.name.clone()));
            self.area = None;
            self.epoch = self.epoch.wrapping_add(1);
        }

        let mut dirty = !same || self.interest != interest;
        if dirty {
            if !same || interest.offers != self.interest.offers {
                inbox.reset();
            }
            if !same || interest.area != self.interest.area {
                self.generated = None;
            }
            if !same || interest.afk != self.interest.afk {
                self.clear_afk();
            }
            self.interest = interest;
            self.state = None;
            tx.send_replace(Some(Source {
                epoch: self.epoch,
                executable: process.executable.clone(),
                interest,
            }));
        }
        let current = snapshot.area.as_ref().map(|a| a.change_key);
        if self.area != current {
            // Generation can arrive before the new game snapshot. Retire
            // a bound visit, but allow the next one to match either order.
            if self.current_area().is_some() {
                self.generated = None;
            }
            self.area = current;
            dirty |= self.away || self.closing.is_some() || self.area_log;
            self.clear_afk();
        }
        if interest.offers {
            dirty |= inbox.observe(snapshot);
        }
        dirty
    }

    fn stop(&mut self, inbox: &mut Inbox, tx: &watch::Sender<Option<Source>>) -> bool {
        if self.source.is_none() {
            return false;
        }
        *self = Self {
            mode: self.mode,
            area_log: self.area_log,
            epoch: self.epoch,
            ..Default::default()
        };
        inbox.reset();
        tx.send_replace(None);
        true
    }

    fn clear_afk(&mut self) {
        self.away = false;
        self.closing = None;
    }

    pub fn receive(
        &mut self,
        batch: Batch,
        inbox: &mut Inbox,
        now: Instant,
        sounds: &mpsc::Sender<Cue>,
    ) -> bool {
        if batch.epoch != self.epoch || self.source.is_none() {
            return false;
        }
        let mut dirty = self.state.replace(batch.state) != Some(batch.state);
        if batch.state != State::Listening || batch.changes.discontinuity {
            dirty |= self.away || self.closing.is_some() || self.generated.is_some();
            self.generated = None;
            self.clear_afk();
        }
        if self.interest.area
            && batch.state == State::Listening
            && let Some(change) = batch.changes.area
        {
            let generated = match change {
                Change::Ready(a) => Some(a),
                Change::Clear => None,
            };
            dirty |= self.generated != generated;
            self.generated = generated;
        }
        if self.interest.afk
            && batch.state == State::Listening
            && let Some(away) = batch.changes.afk
            && self.away != away
        {
            self.away = away;
            self.closing =
                (!away && self.mode == AfkRecap::Mini).then(|| now + Duration::from_millis(2500));
            dirty = true;
        }
        if self.interest.offers {
            dirty |= inbox.receive(batch.epoch, batch.state, batch.changes.offers, now, sounds);
        }
        dirty
    }

    pub fn display(&self, now: Instant) -> AfkRecap {
        if self.away
            || (self.mode == AfkRecap::Mini && self.closing.is_some_and(|until| until > now))
        {
            self.mode
        } else {
            AfkRecap::Off
        }
    }

    pub fn closing_seconds(&self, now: Instant) -> Option<u8> {
        if self.mode != AfkRecap::Mini {
            return None;
        }
        let ms = self.closing?.checked_duration_since(now)?.as_millis();
        (ms > 0).then_some(ms.div_ceil(1000) as u8)
    }

    pub fn preview_area() -> Self {
        Self {
            area_log: true,
            area: Some(1),
            generated: Some(Area {
                tile: 1,
                level: 23,
                kind: crate::domain::client_log::area::Kind::Other,
            }),
            state: Some(State::Listening),
            ..Default::default()
        }
    }

    pub fn current_area(&self) -> Option<Area> {
        self.generated
            .filter(|a| self.area_log && self.area == Some(a.tile))
    }

    pub fn area_label(&self) -> &'static str {
        match (self.area_log, self.state) {
            (false, _) => "Area log: off",
            (true, Some(State::Missing)) => "Area: no log",
            (true, Some(State::Unreadable)) => "Area: log error",
            (true, _) => "Area log: on",
        }
    }

    pub fn label(&self) -> &'static str {
        match (self.mode, self.state) {
            (AfkRecap::Off, _) => "AFK: off",
            (_, Some(State::Missing)) => "AFK: no log",
            (_, Some(State::Unreadable)) => "AFK: log error",
            (AfkRecap::Mini, _) => "AFK: mini",
            (AfkRecap::Full, _) => "AFK: full",
        }
    }
}
