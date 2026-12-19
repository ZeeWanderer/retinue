pub(crate) mod replies;
pub(crate) mod window;

use crate::domain::offers::audio::{Cue, Sound};
use crate::domain::offers::ledger::{FinishedTrade, Ledger};
use crate::domain::offers::replies::{Context, Group, Quick, Replies};
use crate::domain::preferences::keys::Shortcut;
use crate::domain::{
    client_log::State,
    offers::{
        Event, Offer, Options,
        stash::{Bases, Query},
    },
};
use std::{
    collections::VecDeque,
    sync::Arc,
    time::{Duration, Instant},
};

const LIMIT: usize = 32;
const SUPPRESSION: Duration = Duration::from_secs(5);

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub(crate) enum List {
    Incoming,
    Outgoing,
    History,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub(crate) enum Command {
    StashItem,
    StashType,
    Invite,
    Visit,
    Trade,
    Reply,
    Who,
    Quick(Quick),
    Custom(usize),
    Resend,
    Ignore,
    Party,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub(crate) enum Action {
    Window(window::Change),
    Layout,
    Drag,
    Manage,
    Replies(replies::Action),
    Open(u64),
    Toggle,
    ToggleOutgoing,
    ToggleCollapse,
    TogglePartyCopy,
    RequestVolume,
    ArrivalVolume,
    Fold,
    Direction(List),
    Focus(u64),
    Locate(u64),
    Folder(u64),
    Quad(u64),
    Tab(List),
    Select(u64),
    Copy(u64, Command),
    Dismiss(u64),
    Finish(u64),
    ClearHistory,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Outcome {
    Dismissed,
    Finished,
}

#[derive(Default, Clone, Copy)]
pub(crate) struct Grid {
    pub folder: bool,
    pub quad: bool,
}

pub(crate) struct Entry {
    pub id: u64,
    pub offer: Offer,
    pub query: Option<Query>,
    pub here: bool,
    pub grid: Grid,
    arrived: Option<Instant>,
    pub outcome: Option<Outcome>,
    received: Instant,
}

impl Entry {
    fn party_command(&self) -> String {
        if self.offer.incoming {
            format!("/kick {}", self.offer.player)
        } else {
            "/leave".into()
        }
    }

    fn list(&self) -> List {
        match (self.outcome.is_some(), self.offer.incoming) {
            (true, _) => List::History,
            (_, true) => List::Incoming,
            (_, false) => List::Outgoing,
        }
    }
}

#[derive(Default)]
enum Catalog {
    #[default]
    Idle,
    Loading(u64),
    Ready(Bases),
    Unavailable,
}

#[derive(Default)]
pub(crate) struct Inbox {
    catalog: Catalog,
    pub options: Options,
    pub replies: Replies,
    pub context: Context,
    pub state: Option<State>,
    pub town: bool,
    pub copied: Option<(u64, Command)>,
    pub error: Option<String>,
    pub folded: bool,
    focus: Option<u64>,
    pub first_visible: Option<u64>,
    pub stash_open: bool,
    locate: Option<u64>,
    clock: Option<Instant>,
    area: Option<u32>,
    entries: VecDeque<Entry>,
    // Only explicit completions, in completion order. Don't retain chat or player identities.
    pub(super) finished: Option<Arc<VecDeque<FinishedTrade>>>,
    pub ledger: Ledger,
    next_id: u64,
    tab: Option<List>,
    selection: Option<u64>,
}

impl Inbox {
    pub fn visible(&self, snapshot: &retinue_poe2::reader::Snapshot) -> bool {
        use crate::domain::offers::window::Visibility;
        self.options.enabled
            && match self.options.window.visibility {
                Visibility::Always => true,
                Visibility::WithOffers => self.latest().is_some(),
                Visibility::Hidden => false,
            }
            && snapshot.scene == "in_game"
            && snapshot.player.as_ref().is_some_and(|p| p.life != Some(0))
            && !snapshot.panels.iter().any(|(key, open)| {
                *open == Some(true) && !matches!(key.as_str(), "stash" | "inventory")
            })
    }

    pub fn set_options(&mut self, options: Options) {
        self.options = options;
        self.error = None;
        if !options.outgoing {
            self.entries
                .retain(|entry| entry.offer.incoming || entry.outcome.is_some());
            if self.tab == Some(List::Outgoing) {
                self.tab = None;
            }
        }
    }

    pub fn observe(&mut self, snapshot: &retinue_poe2::reader::Snapshot) -> bool {
        let mut changed = false;
        let area = snapshot.area.as_ref().map_or("", |a| a.name.as_str());
        let player = snapshot.player.as_ref().map_or("", |p| p.name.as_str());
        if self.context.area != area || self.context.player != player {
            area.clone_into(&mut self.context.area);
            player.clone_into(&mut self.context.player);
            changed = true;
        }
        let stash_open = snapshot.panels.get("stash") == Some(&Some(true));
        changed |= stash_open != self.stash_open;
        self.stash_open = stash_open;
        if !stash_open {
            self.locate = None;
            if matches!(
                self.copied,
                Some((_, Command::StashItem | Command::StashType))
            ) {
                self.copied = None;
            }
            if matches!(self.catalog, Catalog::Unavailable) {
                self.catalog = Catalog::Idle;
            }
        }
        if let Some(area) = &snapshot.area {
            if self.area != Some(area.change_key) {
                self.area = Some(area.change_key);
                changed |= self.locate.take().is_some();
                for e in &mut self.entries {
                    changed |= e.here;
                    e.here = false;
                }
            }
            let town = area.in_town || area.name.ends_with("Hideout");
            changed |= self.town != town;
            self.town = town;
        }
        changed
    }

    pub fn request_bases(&mut self) -> Option<u64> {
        if !self.stash_open
            || self.folded
            || !matches!(self.catalog, Catalog::Idle)
            || self.alert_list() != Some(List::Incoming)
        {
            return None;
        }
        // Offer IDs keep advancing across resets; an old request cannot
        // populate the next character's queue.
        self.catalog = Catalog::Loading(self.next_id);
        Some(self.next_id)
    }

    pub fn bases_loaded(&mut self, request: u64, bases: Option<Bases>) {
        if !matches!(self.catalog,Catalog::Loading(id) if id==request) {
            return;
        }
        let Some(bases) = bases else {
            self.catalog = Catalog::Unavailable;
            return;
        };
        for entry in &mut self.entries {
            if entry.offer.incoming && entry.outcome.is_none() {
                entry.query = Query::new(&entry.offer.item, Some(&bases));
            }
        }
        self.catalog = Catalog::Ready(bases);
    }

    pub fn reset_session(&mut self) {
        self.finished = None;
        self.ledger = Ledger::default();
    }

    pub fn reset(&mut self) {
        *self = Self {
            next_id: self.next_id,
            options: self.options,
            replies: std::mem::take(&mut self.replies),
            ..Default::default()
        };
    }

    pub fn receive(
        &mut self,
        epoch: u64,
        state: State,
        events: Vec<Event>,
        now: Instant,
        sounds: &tokio::sync::mpsc::Sender<Cue>,
    ) -> bool {
        let mut changed = self.state.replace(state) != Some(state);
        let (mut incoming, mut arrival) = (false, false);
        for event in events {
            match event {
                Event::Offer(offer) => {
                    let request = offer.incoming;
                    if self.insert(offer, now) {
                        incoming |= request;
                        changed = true;
                    }
                }
                Event::Presence { player, here } => {
                    for e in self
                        .entries
                        .iter_mut()
                        .filter(|e| e.outcome.is_none() && e.offer.player == player)
                    {
                        if here
                            && !e.here
                            && e.arrived
                                .is_none_or(|t| now.saturating_duration_since(t) > SUPPRESSION)
                        {
                            arrival = true;
                            e.arrived = Some(now);
                        }
                        changed |= e.here != here;
                        e.here = here;
                    }
                }
            }
        }
        // Coalesce a burst per log read, not per listing from the same buyer.
        for (fire, sound, volume) in [
            (incoming, Sound::Request, self.options.request_volume),
            (arrival, Sound::Arrival, self.options.arrival_volume),
        ] {
            if fire && volume > 0 {
                let _ = sounds.try_send(Cue {
                    epoch,
                    sound,
                    volume,
                });
            }
        }
        changed
    }

    fn insert(&mut self, offer: Offer, now: Instant) -> bool {
        if !offer.incoming && !self.options.outgoing {
            return false;
        }
        let here = self
            .entries
            .iter()
            .any(|e| e.here && e.offer.player == offer.player);
        let arrived = self
            .entries
            .iter()
            .find(|e| e.offer.player == offer.player)
            .and_then(|e| e.arrived);
        let grid = offer
            .location
            .as_ref()
            .map(|pos| {
                let mut grid = self
                    .entries
                    .iter()
                    .find(|e| e.offer.location.as_ref().is_some_and(|l| l.tab == pos.tab))
                    .map(|e| e.grid)
                    .unwrap_or_default();
                grid.quad |= pos.row > 12 || pos.column > 12;
                grid
            })
            .unwrap_or_default();
        let previous = self.focused().map(|e| e.id);
        let duplicate = self
            .entries
            .iter()
            .position(|e| e.outcome != Some(Outcome::Finished) && e.offer.same_request(&offer));
        let mut existing = None;
        if let Some(index) = duplicate {
            if offer.incoming
                && now.saturating_duration_since(self.entries[index].received) <= SUPPRESSION
            {
                return false;
            }
            let old = self.entries.remove(index).unwrap();
            if old.outcome.is_none() {
                existing = Some(old.id);
            }
        }
        let id = existing.unwrap_or_else(|| {
            self.next_id += 1;
            self.next_id
        });
        let query = if offer.incoming {
            let bases = match &self.catalog {
                Catalog::Ready(bases) => Some(bases),
                _ => None,
            };
            Query::new(&offer.item, bases)
        } else {
            None
        };
        self.entries.push_front(Entry {
            query,
            arrived,
            id,
            grid,
            offer,
            received: now,
            outcome: None,
            here,
        });
        if self.entries.len() > LIMIT {
            let index = self
                .entries
                .iter()
                .rposition(|e| e.outcome.is_some())
                .unwrap_or(LIMIT);
            self.entries.remove(index);
        }
        self.focus = previous.or(Some(id));
        true
    }

    pub fn entries(&self, list: List) -> impl DoubleEndedIterator<Item = &Entry> + Clone {
        self.entries.iter().filter(move |e| e.list() == list)
    }

    pub fn active(&self, id: u64) -> Option<&Entry> {
        self.entries
            .iter()
            .find(|e| e.id == id && e.outcome.is_none())
    }

    pub fn tab(&self) -> List {
        self.tab
            .or_else(|| self.latest().map(Entry::list))
            .unwrap_or(List::Incoming)
    }

    pub fn latest(&self) -> Option<&Entry> {
        self.entries(self.alert_list()?).next()
    }

    pub fn focused(&self) -> Option<&Entry> {
        self.entries
            .iter()
            .find(|e| Some(e.id) == self.focus && e.outcome.is_none())
            .or_else(|| self.entries(List::Incoming).next_back())
            .or_else(|| self.entries(List::Outgoing).next_back())
    }

    pub fn alert_list(&self) -> Option<List> {
        self.focused().map(Entry::list)
    }

    pub fn located(&self) -> Option<&Entry> {
        self.focused()
            .filter(|e| self.stash_open && self.locate == Some(e.id))
    }

    // The queue is newest-first, but on screen "next" follows arrival order.
    fn adjacent(&self, forward: bool) -> Option<u64> {
        let active = self.focused()?;
        let mut entries = self.entries(active.list());
        let i = entries.clone().position(|e| e.id == active.id)?;
        let n = entries.clone().count();
        let next = if forward {
            (i + n - 1) % n
        } else {
            (i + 1) % n
        };
        Some(entries.nth(next)?.id)
    }

    pub fn shortcut(&self, key: Shortcut) -> Option<Action> {
        use Shortcut::*;
        if self.folded {
            return None;
        }
        let e = self.focused()?;
        let id = e.id;
        let incoming = e.offer.incoming;
        Some(match key {
            TradeSwitch => {
                let other = if incoming {
                    List::Outgoing
                } else {
                    List::Incoming
                };
                self.entries(other).next()?;
                Action::Direction(other)
            }
            TradePrevious | TradeNext => Action::Focus(self.adjacent(key == TradeNext)?),
            TradeFinish => Action::Finish(id),
            TradeDiscard => Action::Dismiss(id),
            TradeLocate if self.stash_open && incoming && e.offer.location.is_some() => {
                Action::Locate(id)
            }
            TradeWait if incoming => Action::Copy(id, Command::Quick(Quick::Wait)),
            TradeInvite => Action::Copy(id, Command::Invite),
            TradeVisit if !incoming => Action::Copy(id, Command::Visit),
            TradeRequest => Action::Copy(id, Command::Trade),
            TradeGone if incoming => Action::Copy(id, Command::Quick(Quick::Sold)),
            _ => return None,
        })
    }

    fn focus(&mut self, id: u64) {
        self.first_visible = None;
        if self.focus != Some(id) {
            self.locate = None;
        }
        self.focus = Some(id);
    }

    pub fn tick(&mut self, now: Instant) -> bool {
        if self.folded
            || self
                .clock
                .is_some_and(|last| now.saturating_duration_since(last) < Duration::from_secs(1))
        {
            return false;
        }
        self.clock = Some(now);
        true
    }

    pub fn age(&self, entry: &Entry) -> String {
        let seconds = self
            .clock
            .unwrap_or(entry.received)
            .saturating_duration_since(entry.received)
            .as_secs();
        format!("{:02}:{:02}", seconds / 60, seconds % 60)
    }

    pub fn selected(&self) -> Option<&Entry> {
        self.entries(self.tab())
            .find(|e| Some(e.id) == self.selection)
            .or_else(|| self.entries(self.tab()).next())
    }

    pub fn act_shortcut(&mut self, action: Action) -> Option<(&str, String)> {
        let message = self.act(action)?;
        // Finishing advances focus, possibly past the last offer.
        let (id, _) = self.copied.take()?;
        let entry = self.entries.iter().find(|e| e.id == id)?;
        Some((&entry.offer.player, message))
    }

    pub fn act(&mut self, action: Action) -> Option<String> {
        self.copied = None;
        match action {
            Action::Fold => self.folded = !self.folded,
            Action::Direction(dir) => {
                if self.alert_list() != Some(dir) && dir != List::History {
                    let id = self.entries(dir).next_back()?.id;
                    self.focus(id);
                }
            }
            Action::Focus(id) => {
                if self
                    .entries
                    .iter()
                    .any(|e| e.id == id && e.outcome.is_none())
                {
                    self.focus(id);
                }
            }
            Action::Locate(id) => {
                if self.stash_open
                    && self.entries.iter().any(|e| {
                        e.id == id
                            && e.outcome.is_none()
                            && e.offer.incoming
                            && e.offer.location.is_some()
                    })
                {
                    self.focus(id);
                    self.locate = (self.locate != Some(id)).then_some(id);
                }
            }
            Action::Folder(id) | Action::Quad(id) => {
                let e = self.located().filter(|e| e.id == id)?;
                let tab = e.offer.location.as_ref()?.tab.clone();
                let mut grid = e.grid;
                if matches!(action, Action::Folder(_)) {
                    grid.folder = !grid.folder;
                } else {
                    grid.quad = !grid.quad;
                }
                for e in &mut self.entries {
                    if e.offer.location.as_ref().is_some_and(|l| l.tab == tab) {
                        e.grid = grid;
                    }
                }
            }
            Action::Tab(tab) => {
                self.tab = Some(tab);
                self.selection = None;
            }
            Action::Select(id) | Action::Open(id) => {
                let entry = self.entries.iter().find(|e| e.id == id)?;
                self.tab = Some(entry.list());
                self.selection = Some(id);
                if entry.outcome.is_none() {
                    self.focus(id);
                }
            }
            Action::Dismiss(id) | Action::Finish(id) => {
                if self.focused().is_some_and(|e| e.id == id) {
                    self.first_visible = None;
                    self.focus = self.adjacent(true).filter(|&next| next != id);
                    self.locate = None;
                }
                let entry = self
                    .entries
                    .iter_mut()
                    .find(|e| e.id == id && e.outcome.is_none())?;
                entry.outcome = Some(if matches!(action, Action::Finish(_)) {
                    self.ledger.record(&entry.offer);
                    self.finished = Some(Arc::new(
                        self.ledger.history.iter().take(4).cloned().collect(),
                    ));
                    Outcome::Finished
                } else {
                    Outcome::Dismissed
                });
                entry.here = false;
                if self.options.copy_party_on_done && entry.outcome == Some(Outcome::Finished) {
                    self.copied = Some((id, Command::Party));
                    return Some(entry.party_command());
                }
            }
            Action::ClearHistory => {
                self.entries.retain(|e| e.outcome.is_none());
                self.reset_session();
            }
            Action::Copy(id, Command::Party) => {
                let entry = self
                    .entries
                    .iter()
                    .find(|e| e.id == id && e.outcome == Some(Outcome::Finished))?;
                self.copied = Some((id, Command::Party));
                return Some(entry.party_command());
            }
            Action::Copy(id, command) => {
                let entry = self.active(id)?;
                let name = &entry.offer.player;
                let incoming = entry.offer.incoming;
                let whisper =
                    |text: &str| format!("@{name} {}", self.context.expand(text, &entry.offer));
                let text = match command {
                    Command::StashItem if self.stash_open => entry.query.as_ref()?.item.clone(),
                    Command::StashType if self.stash_open => entry.query.as_ref()?.base.clone()?,
                    Command::Invite => format!("/invite {name}"),
                    Command::Visit if !entry.offer.incoming => format!("/hideout {name}"),
                    Command::Trade => format!("/tradewith {name}"),
                    Command::Reply => format!("@{name} "),
                    Command::Who => format!("/whois {name}"),
                    Command::Quick(q) => whisper(self.replies.quick(q, incoming)?),
                    Command::Custom(i) => {
                        whisper(self.replies.entries(Group::direction(incoming)).get(i)?)
                    }
                    Command::Resend if !entry.offer.incoming => {
                        format!("@{name} {}", entry.offer.outgoing_request.as_ref()?)
                    }
                    Command::Ignore if !entry.offer.incoming => format!("/ignore {name}"),
                    _ => return None,
                };
                self.focus(id);
                if command == Command::Trade {
                    self.locate = None;
                }
                self.copied = Some((id, command));
                return Some(text);
            }
            Action::Layout
            | Action::Window(_)
            | Action::Drag
            | Action::Manage
            | Action::Replies(_)
            | Action::Toggle
            | Action::ToggleOutgoing
            | Action::ToggleCollapse
            | Action::TogglePartyCopy
            | Action::RequestVolume
            | Action::ArrivalVolume => {}
        }
        None
    }

    pub fn trades_preview() -> Self {
        let mut inbox = Self::preview();
        let ids: Vec<_> = inbox.entries.iter().map(|entry| entry.id).collect();
        for id in ids {
            inbox.act(Action::Finish(id));
        }
        let now = Instant::now();
        let req = inbox.ledger.request(now).unwrap();
        inbox.ledger.priced(
            req,
            vec![crate::data::evaluation::ListingRate {
                currency: "Divine Orb".into(),
                factor: 50.,
            }],
            now,
        );
        inbox
    }

    pub fn preview() -> Self {
        use crate::domain::offers::Location;
        let mut inbox = Self {
            options: Options {
                enabled: true,
                ..Default::default()
            },
            town: true,
            state: Some(State::Listening),
            ..Default::default()
        };
        for (incoming, player, item, price) in [
            (false, "SilverLeaf", "20 Chaos Orb", "2 Divine Orb"),
            (true, "Stormcaller", "Sapphire Ring", "3 exalted"),
            (
                true,
                "Nightfall",
                "Terror Carving Waystone (Tier 15)",
                "5 exalted",
            ),
        ] {
            inbox.insert(
                Offer {
                    incoming,
                    outgoing_request: (!incoming).then(|| {
                        format!("Hi, I'd like to buy your {item} for my {price} in Standard")
                    }),
                    player: player.into(),
                    league: "Standard".into(),
                    item: item.into(),
                    price: Some(price.into()),
                    location: incoming.then(|| Location {
                        tab: "Maps".into(),
                        column: 7,
                        row: 3,
                    }),
                },
                Instant::now(),
            );
        }
        inbox.entries[0].here = true;
        let bases = Bases::from_items(
            ["Waystone", "Sapphire Ring"]
                .map(|base| crate::data::evaluation::MarketItem {
                    base: base.into(),
                    name: None,
                })
                .into(),
        );
        inbox.catalog = Catalog::Loading(inbox.next_id);
        inbox.bases_loaded(inbox.next_id, bases);
        inbox.focus(inbox.entries[0].id);
        inbox
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        Observation, Status,
        domain::client_log::{Batch, Changes},
        presentation::client_log::Feed,
    };
    use retinue_poe2::{
        process::Process,
        reader::{Area, Player, Snapshot},
    };
    use tokio::sync::watch;

    fn game(name: &str, area: u32) -> Observation {
        Observation {
            status: Status::Observed,
            process: Some(Process {
                pid: 3,
                started: 4,
                executable: "/game/PathOfExile.exe".into(),
                image_base: 5,
            }),
            snapshot: Some(Snapshot {
                scene: "in_game".into(),
                player: Some(Player {
                    name: name.into(),
                    class: None,
                    level: 20,
                    experience: None,
                    gold: None,
                    life: None,
                }),
                area: Some(Area {
                    name: "Act 2".into(),
                    in_town: false,
                    change_key: area,
                }),
                ..Default::default()
            }),
            error: None,
        }
    }

    fn trade(name: &str) -> Offer {
        Offer {
            incoming: true,
            outgoing_request: None,
            player: name.into(),
            league: "Standard".into(),
            item: "Gold Ring".into(),
            price: None,
            location: None,
        }
    }

    #[test]
    fn window_visibility_neither_subscribes_nor_discards_offers() {
        use crate::domain::offers::window::Visibility;
        let snapshot = game("A", 1).snapshot.unwrap();
        let mut inbox = Inbox::default();
        inbox.options.window.visibility = Visibility::Always;
        assert!(!inbox.visible(&snapshot));
        inbox.options.enabled = true;
        assert!(inbox.visible(&snapshot));
        inbox.options.window.visibility = Visibility::WithOffers;
        assert!(!inbox.visible(&snapshot));
        inbox.insert(trade("Trader"), Instant::now());
        assert!(inbox.visible(&snapshot));
        inbox.options.window.visibility = Visibility::Hidden;
        assert!(!inbox.visible(&snapshot));
        assert_eq!(inbox.latest().unwrap().offer.player, "Trader");
    }

    #[test]
    fn inventory_and_stash_leave_the_trade_column_available() {
        let inbox = Inbox::preview();
        let mut snapshot = game("A", 1).snapshot.unwrap();
        snapshot.panels.insert("inventory".into(), Some(true));
        snapshot.panels.insert("stash".into(), Some(true));
        assert!(inbox.visible(&snapshot));
        snapshot.panels.insert("passive_tree".into(), Some(true));
        assert!(!inbox.visible(&snapshot));
        snapshot.panels.clear();
        snapshot.player.as_mut().unwrap().life = Some(0);
        assert!(!inbox.visible(&snapshot));
    }

    #[test]
    fn area_demand_is_independent_and_requires_a_matching_live_tile() {
        use crate::domain::client_log::area::{Area, Change, Kind};
        let (tx, rx) = watch::channel(None);
        let (sounds, _) = tokio::sync::mpsc::channel(2);
        let mut feed = Feed::default();
        let mut inbox = Inbox::default();
        feed.area_log = true;
        assert!(feed.sync(Some(&game("A", 1)), &mut inbox, &tx));
        let source = rx.borrow().clone().unwrap();
        assert!(source.interest.area && !source.interest.offers && !source.interest.afk);
        let info = Area {
            level: 80,
            kind: Kind::Expedition,
            tile: 22,
        };
        let batch = |change| Batch {
            epoch: source.epoch,
            state: State::Listening,
            changes: Changes {
                area: Some(change),
                ..Default::default()
            },
        };
        let now = Instant::now();
        feed.receive(batch(Change::Ready(info)), &mut inbox, now, &sounds);
        assert!(feed.current_area().is_none());
        feed.sync(Some(&game("A", 22)), &mut inbox, &tx);
        assert_eq!(feed.current_area(), Some(info));
        feed.sync(Some(&game("A", 23)), &mut inbox, &tx);
        feed.sync(Some(&game("A", 22)), &mut inbox, &tx);
        assert!(feed.current_area().is_none());
        feed.receive(batch(Change::Ready(info)), &mut inbox, now, &sounds);
        assert_eq!(feed.current_area(), Some(info));
        feed.receive(batch(Change::Clear), &mut inbox, now, &sounds);
        assert!(feed.current_area().is_none());
        feed.sync(Some(&game("B", 22)), &mut inbox, &tx);
        assert!(!feed.receive(batch(Change::Ready(info)), &mut inbox, now, &sounds));
        assert!(feed.current_area().is_none());
        feed.area_log = false;
        feed.sync(Some(&game("B", 22)), &mut inbox, &tx);
        assert!(rx.borrow().is_none());
    }

    #[test]
    fn afk_and_offers_share_one_feed_without_leaking_across_areas_or_characters() {
        use crate::domain::preferences::AfkRecap;
        let (tx, rx) = watch::channel(None);
        let (sounds, mut cues) = tokio::sync::mpsc::channel(2);
        let mut inbox = Inbox::default();
        let mut log = Feed::default();
        let now = Instant::now();
        log.mode = AfkRecap::Mini;
        assert!(log.sync(Some(&game("A", 1)), &mut inbox, &tx));
        let first = rx.borrow().clone().unwrap();
        assert!(first.interest.afk && !first.interest.offers);
        let msg = |epoch, afk| Batch {
            epoch,
            state: State::Listening,
            changes: Changes {
                afk: Some(afk),
                ..Default::default()
            },
        };
        assert!(log.receive(msg(first.epoch, true), &mut inbox, now, &sounds));
        assert_eq!(log.display(now), AfkRecap::Mini);
        assert!(inbox.state.is_none());
        assert!(log.receive(msg(first.epoch, false), &mut inbox, now, &sounds));
        assert_eq!(log.closing_seconds(now), Some(3));
        assert_eq!(
            log.display(now + Duration::from_millis(2499)),
            AfkRecap::Mini
        );
        assert_eq!(
            log.display(now + Duration::from_millis(2500)),
            AfkRecap::Off
        );
        assert!(log.receive(msg(first.epoch, true), &mut inbox, now, &sounds));
        assert_eq!(log.closing_seconds(now), None);
        inbox.options.enabled = true;
        assert!(log.sync(Some(&game("A", 1)), &mut inbox, &tx));
        let both = rx.borrow().clone().unwrap();
        assert!(both.interest.afk && both.interest.offers);
        assert_eq!(log.display(now), AfkRecap::Mini);
        assert!(log.sync(Some(&game("A", 2)), &mut inbox, &tx));
        assert_eq!(log.display(now), AfkRecap::Off);
        log.mode = AfkRecap::Full;
        log.receive(msg(both.epoch, true), &mut inbox, now, &sounds);
        assert_eq!(log.display(now), AfkRecap::Full);
        log.receive(msg(both.epoch, false), &mut inbox, now, &sounds);
        assert_eq!(log.display(now), AfkRecap::Off);
        log.receive(msg(both.epoch, true), &mut inbox, now, &sounds);
        log.receive(
            Batch {
                epoch: both.epoch,
                state: State::Missing,
                changes: Changes::default(),
            },
            &mut inbox,
            now,
            &sounds,
        );
        assert_eq!(log.display(now), AfkRecap::Off);
        assert_eq!(log.label(), "AFK: no log");
        assert!(log.sync(Some(&game("B", 2)), &mut inbox, &tx));
        assert!(!log.receive(msg(both.epoch, true), &mut inbox, now, &sounds));
        assert_eq!(log.display(now), AfkRecap::Off);
        assert!(cues.try_recv().is_err());
    }

    #[test]
    fn disabled_by_default_and_late_batches_cannot_cross_character_or_stop() {
        let (tx, rx) = watch::channel(None);
        let mut inbox = Inbox::default();
        let mut log = Feed::default();
        let first = game("A", 1);
        assert!(!log.sync(Some(&first), &mut inbox, &tx));
        assert!(rx.borrow().is_none());
        inbox.options.enabled = true;
        assert!(log.sync(Some(&first), &mut inbox, &tx));
        let epoch = rx.borrow().as_ref().unwrap().epoch;
        let send = |name: &str| Batch {
            epoch,
            state: State::Listening,
            changes: Changes {
                offers: vec![
                    Event::Offer(trade("Buyer")),
                    Event::Presence {
                        player: name.into(),
                        here: true,
                    },
                ],
                ..Default::default()
            },
        };
        let now = Instant::now();
        let (sounds, mut cues) = tokio::sync::mpsc::channel(2);
        assert!(log.receive(send("Other"), &mut inbox, now, &sounds));
        assert_eq!(cues.try_recv().unwrap().sound, Sound::Request);
        assert!(cues.try_recv().is_err());
        assert!(!inbox.latest().unwrap().here);
        assert!(log.receive(send("Buyer"), &mut inbox, now, &sounds));
        assert_eq!(cues.try_recv().unwrap().sound, Sound::Arrival);
        assert!(!log.receive(send("Buyer"), &mut inbox, now, &sounds));
        assert!(cues.try_recv().is_err());
        assert!(inbox.latest().unwrap().here);
        assert!(log.sync(Some(&game("A", 2)), &mut inbox, &tx));
        assert!(!inbox.latest().unwrap().here);
        assert!(log.sync(Some(&game("B", 2)), &mut inbox, &tx));
        assert!(!log.receive(send("Buyer"), &mut inbox, now, &sounds));
        assert!(inbox.latest().is_none());
        inbox.options.enabled = false;
        assert!(log.sync(Some(&first), &mut inbox, &tx));
        assert!(rx.borrow().is_none());
        assert!(!log.receive(send("Buyer"), &mut inbox, now, &sounds));
    }

    #[test]
    fn mini_trade_history_is_bounded_by_completion_order_not_whispers() {
        let mut inbox = Inbox::preview();
        let ids = inbox
            .entries(List::Incoming)
            .map(|e| e.id)
            .collect::<Vec<_>>();
        inbox.act(Action::Finish(ids[0]));
        let first = inbox.finished.clone().unwrap();
        inbox.act(Action::Finish(ids[1]));
        inbox.act(Action::Finish(ids[1]));
        assert_eq!(first.len(), 1);
        let history = inbox.finished.as_ref().unwrap();
        assert_eq!(history.len(), 2);
        assert_eq!(history[0].item, "Sapphire Ring");
        assert!(history[0].sale);
        let template = || {
            let mut other = Inbox::preview();
            other.entries.pop_back().unwrap().offer
        };
        for i in 0..6 {
            let mut offer = template();
            offer.item = format!("Item {i}");
            assert!(inbox.insert(offer, Instant::now()));
            let id = inbox.entries(List::Outgoing).next().unwrap().id;
            inbox.act(Action::Finish(id));
        }
        let history = inbox.finished.as_ref().unwrap();
        assert_eq!(history.len(), 4);
        assert_eq!(history[0].item, "Item 5");
        assert_eq!(history[3].item, "Item 2");
        assert!(!history[0].sale);
        assert_eq!(inbox.ledger.totals.count, 8);
        inbox.act(Action::ClearHistory);
        assert_eq!(inbox.ledger.totals.count, 0);
        assert!(inbox.finished.is_none());
        inbox.reset();
        assert!(inbox.finished.is_none());
    }

    #[test]
    fn duplicate_window_history_and_copy_target_are_independent_of_sort_order() {
        let mut inbox = Inbox::default();
        let now = Instant::now();
        assert!(inbox.insert(trade("A"), now));
        let id = inbox.latest().unwrap().id;
        inbox.act(Action::Open(id));
        inbox.insert(trade("B"), now);
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Invite)).as_deref(),
            Some("/invite A")
        );
        assert_eq!(inbox.act(Action::Copy(id, Command::Visit)), None);
        inbox.act(Action::Dismiss(id));
        assert_eq!(inbox.act(Action::Copy(id, Command::Trade)), None);
        assert!(!inbox.insert(trade("A"), now + Duration::from_secs(5)));
        assert_eq!(inbox.entries(List::History).count(), 1);
        assert!(inbox.insert(trade("A"), now + Duration::from_secs(6)));
        assert_eq!(inbox.entries(List::History).count(), 0);
        assert_eq!(inbox.entries(List::Incoming).count(), 2);
        assert_eq!(inbox.act(Action::Copy(id, Command::Reply)), None);
        for n in 0..100 {
            inbox.insert(trade(&n.to_string()), now);
        }
        assert_eq!(inbox.entries.len(), LIMIT);
    }

    #[test]
    fn trade_templates_bind_once_to_the_offer_and_use_current_area() {
        let mut inbox = Inbox::default();
        let now = Instant::now();
        let mut sale = trade("Buyer");
        sale.item = "Unknown {price}".into();
        inbox.insert(sale, now);
        let buyer = inbox.focused().unwrap().id;
        let first = Action::Copy(buyer, Command::Custom(0));
        let message = "{player} in {area}: {itemname}, {price} for {trader}";
        inbox.replies.set(Group::Incoming, 0, message).unwrap();
        inbox
            .replies
            .set(Group::Outgoing, 0, "Visiting {trader}")
            .unwrap();
        inbox
            .replies
            .set(Group::Quick, Quick::Wait as usize, "One minute, {trader}")
            .unwrap();
        inbox.observe(game("Hero", 9).snapshot.as_ref().unwrap());
        assert_eq!(
            inbox.act(first).as_deref(),
            Some("@Buyer Hero in Act 2: Unknown {price}, N/A for Buyer")
        );
        let wait = inbox.shortcut(Shortcut::TradeWait).unwrap();
        let (player, reply) = inbox.act_shortcut(wait).unwrap();
        assert_eq!(
            (player, reply.as_str()),
            ("Buyer", "@Buyer One minute, Buyer")
        );
        let mut other = trade("Seller");
        other.incoming = false;
        inbox.insert(other, now);
        let id = inbox.entries(List::Outgoing).next().unwrap().id;
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Custom(0))).as_deref(),
            Some("@Seller Visiting Seller")
        );
        assert_eq!(inbox.act(Action::Copy(id, Command::Custom(1))), None);
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Quick(Quick::Wait))),
            None
        );
        inbox.act(Action::Dismiss(buyer));
        assert_eq!(inbox.act(first), None);
        inbox.reset();
        assert_eq!(inbox.replies.entries(Group::Incoming), [message]);
        assert!(inbox.context.area.is_empty() && inbox.context.player.is_empty());
    }

    #[test]
    fn party_copy_is_opt_in_and_bound_to_the_completed_offer() {
        let mut inbox = Inbox::default();
        let now = Instant::now();
        let party = |id| Action::Copy(id, Command::Party);
        inbox.insert(trade("Oak"), now);
        let oak = inbox.latest().unwrap().id;
        assert_eq!(inbox.act(party(oak)), None);
        assert_eq!(inbox.act(Action::Finish(oak)), None);
        assert_eq!(inbox.act(party(oak)).as_deref(), Some("/kick Oak"));
        assert_eq!(inbox.act(Action::Finish(oak)), None);
        assert_eq!(inbox.ledger.totals.count, 1);

        inbox.options.copy_party_on_done = true;
        inbox.insert(trade("Ash"), now);
        inbox.insert(trade("Elm"), now);
        let elm = inbox.latest().unwrap().id;
        let done = inbox.shortcut(Shortcut::TradeFinish).unwrap();
        let (player, copy) = inbox.act_shortcut(done).unwrap();
        assert_eq!((player, copy.as_str()), ("Ash", "/kick Ash"));
        assert_eq!(inbox.focused().unwrap().id, elm);
        assert_eq!(inbox.act(Action::Dismiss(elm)), None);
        assert_eq!(inbox.act(party(elm)), None);

        inbox.insert(
            Offer {
                incoming: false,
                ..trade("Willow")
            },
            now,
        );
        let seller = inbox.latest().unwrap().id;
        let done = inbox.shortcut(Shortcut::TradeFinish).unwrap();
        let (player, copy) = inbox.act_shortcut(done).unwrap();
        assert_eq!((player, copy.as_str()), ("Willow", "/leave"));
        assert!(inbox.focused().is_none());
        assert_eq!(inbox.act(party(seller)).as_deref(), Some("/leave"));
        assert_eq!(inbox.ledger.totals.count, 3);
        inbox.act(Action::ClearHistory);
        assert_eq!(inbox.act(party(seller)), None);
    }

    #[test]
    fn shortcuts_follow_arrival_order_without_retargeting_on_new_whispers() {
        use Shortcut::*;
        let mut inbox = Inbox::default();
        let now = Instant::now();
        let press = |q: &mut Inbox, k| q.act(q.shortcut(k).unwrap());
        for name in ["A", "B", "C"] {
            inbox.insert(trade(name), now);
        }
        assert_eq!(inbox.shortcut(TradeSwitch), None);
        assert_eq!(press(&mut inbox, TradeInvite).as_deref(), Some("/invite A"));
        press(&mut inbox, TradePrevious);
        assert_eq!(
            press(&mut inbox, TradeRequest).as_deref(),
            Some("/tradewith C")
        );
        press(&mut inbox, TradeNext);
        press(&mut inbox, TradeNext);
        let b = inbox.focused().unwrap().id;
        assert_eq!(inbox.focused().unwrap().offer.player, "B");
        inbox.insert(trade("D"), now);
        assert_eq!(inbox.focused().unwrap().id, b);
        press(&mut inbox, TradeDiscard);
        assert_eq!(inbox.focused().unwrap().offer.player, "C");
        assert_eq!(inbox.act(Action::Copy(b, Command::Trade)), None);
        press(&mut inbox, TradeFinish);
        assert_eq!(inbox.focused().unwrap().offer.player, "D");
        press(&mut inbox, TradeFinish);
        press(&mut inbox, TradeFinish);
        assert_eq!(inbox.shortcut(TradeInvite), None);
    }

    #[test]
    fn stash_search_resolves_once_per_inbox_and_rejects_stale_results() {
        let mut inbox = Inbox::default();
        let now = Instant::now();
        let bases = || {
            Bases::from_items(vec![crate::data::evaluation::MarketItem {
                base: "Gold Ring".into(),
                name: None,
            }])
        };
        let copy = |id| Action::Copy(id, Command::StashType);
        inbox.insert(trade("A"), now);
        let first = inbox.focused().unwrap().id;
        assert!(inbox.request_bases().is_none());
        assert!(inbox.act(Action::Copy(first, Command::StashItem)).is_none());
        inbox.stash_open = true;
        let old = inbox.request_bases().unwrap();
        assert!(inbox.request_bases().is_none());
        inbox.reset();
        inbox.stash_open = true;
        inbox.insert(trade("B"), now);
        let id = inbox.focused().unwrap().id;
        let current = inbox.request_bases().unwrap();
        inbox.bases_loaded(old, bases());
        assert!(inbox.act(copy(id)).is_none());
        assert_eq!(
            inbox.act(Action::Copy(id, Command::StashItem)).as_deref(),
            Some("Gold Ring")
        );
        inbox.bases_loaded(current, bases());
        assert_eq!(inbox.act(copy(id)).as_deref(), Some("\"Gold Ring\""));
        inbox.insert(trade("C"), now);
        assert!(inbox.request_bases().is_none());
        let second = inbox.entries(List::Incoming).next().unwrap().id;
        assert_eq!(inbox.act(copy(second)).as_deref(), Some("\"Gold Ring\""));
        inbox.act(Action::Dismiss(second));
        assert!(inbox.act(copy(second)).is_none());
        inbox.observe(&game("B", 1).snapshot.unwrap());
        assert!(inbox.act(copy(id)).is_none());
    }

    #[test]
    fn failed_catalog_allows_full_search_and_retries_only_on_reopen() {
        let mut inbox = Inbox::default();
        inbox.insert(trade("A"), Instant::now());
        inbox.stash_open = true;
        let id = inbox.focused().unwrap().id;
        let request = inbox.request_bases().unwrap();
        inbox.bases_loaded(request, None);
        assert!(inbox.request_bases().is_none());
        assert_eq!(
            inbox.act(Action::Copy(id, Command::StashItem)).as_deref(),
            Some("Gold Ring")
        );
        assert!(inbox.act(Action::Copy(id, Command::StashType)).is_none());
        let mut s = game("A", 1).snapshot.unwrap();
        inbox.observe(&s);
        s.panels.insert("stash".into(), Some(true));
        inbox.observe(&s);
        assert!(inbox.request_bases().is_some());
    }

    #[test]
    fn stash_marker_respects_tab_options_and_ends_with_stash_or_selection() {
        let mut inbox = Inbox::preview();
        let mut game = game("A", 1);
        game.snapshot
            .as_mut()
            .unwrap()
            .panels
            .insert("stash".into(), Some(true));
        assert!(inbox.observe(game.snapshot.as_ref().unwrap()));
        let id = inbox.focused().unwrap().id;
        inbox.act(Action::Locate(id));
        inbox.act(Action::Quad(id));
        inbox.act(Action::Folder(id));
        assert!(inbox.located().unwrap().grid.quad);
        inbox.act(inbox.shortcut(Shortcut::TradePrevious).unwrap());
        assert!(inbox.located().is_none());
        let id = inbox.focused().unwrap().id;
        inbox.act(Action::Locate(id));
        assert!(inbox.located().unwrap().grid.folder);
        game.snapshot.as_mut().unwrap().panels.clear();
        assert!(inbox.observe(game.snapshot.as_ref().unwrap()));
        assert!(inbox.located().is_none());
        assert!(inbox.shortcut(Shortcut::TradeLocate).is_none());
    }

    #[test]
    fn outgoing_controls_are_direction_specific_and_completion_is_explicit() {
        let mut inbox = Inbox::preview();
        inbox.act(Action::Tab(List::Outgoing));
        let id = inbox.selected().unwrap().id;
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Quick(Quick::Sold))),
            None
        );
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Invite)).as_deref(),
            Some("/invite SilverLeaf")
        );
        assert!(
            inbox
                .act(Action::Copy(id, Command::Resend))
                .unwrap()
                .starts_with("@SilverLeaf Hi, I'd like")
        );
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Visit)).as_deref(),
            Some("/hideout SilverLeaf")
        );
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Trade)).as_deref(),
            Some("/tradewith SilverLeaf")
        );
        assert_eq!(
            inbox.act(Action::Copy(id, Command::Reply)).as_deref(),
            Some("@SilverLeaf ")
        );
        inbox.act(Action::Finish(id));
        assert_eq!(
            inbox.entries(List::History).next().unwrap().outcome,
            Some(Outcome::Finished)
        );
        inbox.set_options(Options {
            outgoing: false,
            ..inbox.options
        });
        assert_eq!(inbox.tab(), List::Incoming);
        assert_eq!(inbox.entries(List::History).count(), 1);
    }
}
