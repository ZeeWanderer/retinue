use crate::domain::{
    live_search::{Listings, Mode},
    offers::audio::{Cue, Sound},
};
use std::{
    collections::VecDeque,
    time::{Duration, Instant},
};
use tokio::sync::{mpsc, watch};

pub(super) enum Destination {
    Results,
    Live { name: String, color: Option<String> },
}

#[derive(Clone)]
struct Favorite {
    key: String,
    name: String,
    color: Option<String>,
}

pub(crate) struct Notice {
    favorite: Favorite,
    count: u32,
    until: Instant,
}

impl Notice {
    pub fn text(&self) -> String {
        format!("{} \u{d7} {} newly listed", self.count, self.favorite.name)
    }

    pub fn color(&self) -> Option<&String> {
        self.favorite.color.as_ref()
    }
}

#[derive(Default)]
pub(crate) struct Alerts {
    pub mode: Mode,
    searches: VecDeque<Favorite>,
    pub notices: VecDeque<Notice>,
    last_sound: Option<Instant>,
}

impl Alerts {
    pub fn register(&mut self, key: String, name: String, color: Option<String>) {
        self.searches.retain(|s| s.key != key);
        self.searches.push_front(Favorite { key, name, color });
        self.searches.truncate(20);
    }

    pub fn sync(&mut self, active: &watch::Sender<Vec<String>>) {
        let keys = if self.mode == Mode::Off {
            self.notices.clear();
            Vec::new()
        } else {
            self.searches.iter().map(|s| s.key.clone()).collect()
        };
        active.send_replace(keys);
    }

    pub fn deadline(&self) -> Option<Instant> {
        self.notices.back().map(|n| n.until)
    }

    pub fn expire(&mut self, now: Instant) -> bool {
        let old = self.notices.len();
        self.notices.retain(|n| n.until > now);
        old != self.notices.len()
    }

    pub fn receive(&mut self, event: Listings, now: Instant, sounds: &mpsc::Sender<Cue>) {
        if self.mode == Mode::Off {
            return;
        }
        let Some(favorite) = self.searches.iter().find(|s| s.key == event.key) else {
            return;
        };
        let mut count = u32::from(event.count);
        if let Some(previous) = self
            .notices
            .iter()
            .position(|n| n.favorite.key == event.key)
            .and_then(|index| self.notices.remove(index))
            && previous.until > now
        {
            count = count.saturating_add(previous.count);
        }
        self.notices.push_front(Notice {
            favorite: favorite.clone(),
            count,
            until: now + Duration::from_secs(5),
        });
        self.notices.truncate(4);
        if self.mode == Mode::Sound
            && self
                .last_sound
                .is_none_or(|at| now.saturating_duration_since(at) >= Duration::from_secs(1))
        {
            self.last_sound = Some(now);
            let _ = sounds.try_send(Cue {
                epoch: 0,
                sound: Sound::Listing,
                volume: 75,
            });
        }
    }

    pub fn preview() -> Self {
        let mut alerts = Self {
            mode: Mode::Silent,
            ..Default::default()
        };
        let (sender, _) = mpsc::channel(1);
        for (key, color, count) in [
            ("Gold Ring", "sky-blue", 2),
            ("Life and resistances", "bright-green", 1),
        ] {
            alerts.register(key.into(), key.into(), Some(color.into()));
            alerts.receive(
                Listings {
                    key: key.into(),
                    count,
                },
                Instant::now(),
                &sender,
            );
        }
        alerts
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn notices_require_opt_in_and_expire_independently_of_the_panel() {
        let mut alerts = Alerts::default();
        let (sender, mut rx) = mpsc::channel(4);
        let (active, keys) = watch::channel(Vec::new());
        let event = || Listings {
            key: "id".into(),
            count: 2,
        };
        let now = Instant::now();
        alerts.register("id".into(), "Rings".into(), None);
        alerts.sync(&active);
        alerts.receive(event(), now, &sender);
        assert!(keys.borrow().is_empty());
        assert!(alerts.notices.is_empty());
        alerts.mode = Mode::Silent;
        alerts.sync(&active);
        assert_eq!(*keys.borrow(), ["id"]);
        alerts.receive(event(), now, &sender);
        assert!(rx.try_recv().is_err());
        alerts.mode = Mode::Sound;
        alerts.receive(event(), now, &sender);
        alerts.receive(event(), now, &sender);
        assert_eq!(alerts.notices.len(), 1);
        assert_eq!(alerts.notices[0].text(), "6 \u{d7} Rings newly listed");
        assert_eq!(rx.try_recv().unwrap().sound, Sound::Listing);
        assert!(rx.try_recv().is_err());
        assert!(alerts.expire(now + Duration::from_secs(5)));
        assert!(alerts.deadline().is_none());
        alerts.mode = Mode::Off;
        alerts.sync(&active);
        assert!(keys.borrow().is_empty());
    }
}
