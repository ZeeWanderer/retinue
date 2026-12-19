//! One bounded log cursor per game session, shared by opt-in consumers.
mod afk;
pub(crate) mod area;
mod tail;

use super::{
    offers::{Event, messages},
    trade::Reply,
};
use retinue_ui::schedule::Ping;
use std::{path::PathBuf, time::Duration};
use tokio::sync::{mpsc, watch};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct Interest {
    pub offers: bool,
    pub afk: bool,
    pub area: bool,
}

#[derive(Clone)]
pub(crate) struct Source {
    pub epoch: u64,
    pub interest: Interest,
    pub executable: PathBuf,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum State {
    Listening,
    Missing,
    Unreadable,
}

#[derive(Default)]
pub(crate) struct Changes {
    pub discontinuity: bool,
    pub afk: Option<bool>,
    pub area: Option<area::Change>,
    pub offers: Vec<Event>,
}

impl Changes {
    fn observe(&mut self, line: &str, interest: Interest) {
        let Some(text) = payload(line) else { return };
        if interest.afk
            && let Some(away) = afk::parse(text)
        {
            self.afk = Some(away);
        } else if interest.offers
            && let Some(event) = messages::decode(text)
        {
            self.offers.push(event);
        }
    }
}

pub(super) fn payload(line: &str) -> Option<&str> {
    // Only the payload of the actual log envelope can be a whisper or system line.
    let (header, text) = line.split_once("] ")?;
    let (prefix, pid) = header.split_once("[INFO Client ")?;
    if pid.parse::<u32>().is_err()
        || !prefix
            .bytes()
            .all(|b| b.is_ascii_hexdigit() || b" /:.-".contains(&b))
    {
        return None;
    }
    if !text.starts_with(['@', ':', '<']) {
        return None;
    }
    Some(text)
}

pub(crate) struct Batch {
    pub epoch: u64,
    pub state: State,
    pub changes: Changes,
}

pub(crate) async fn listen(
    mut source: watch::Receiver<Option<Source>>,
    sender: mpsc::Sender<Reply>,
    wake: Ping,
) {
    let mut cursor = None;
    let mut state = None;
    let mut previous = Interest::default();
    loop {
        let current = source.borrow_and_update().clone();
        let Some(current) = current else {
            cursor = None;
            if source.changed().await.is_err() {
                return;
            }
            continue;
        };
        let mut reader = match cursor.take() {
            Some((epoch, tail)) if epoch == current.epoch => tail,
            _ => {
                state = None;
                previous = current.interest;
                tail::Tail::new(&current.executable)
            }
        };
        // At a preference boundary drain unread lines only for continuous subscribers.
        // Reopening at EOF here could lose the previous subscriber's last update.
        let interest = Interest {
            afk: previous.afk && current.interest.afk,
            offers: previous.offers && current.interest.offers,
            area: current.interest.area,
        };
        if previous != current.interest {
            state = None;
        }
        previous = current.interest;
        let Ok((next, result)) = tokio::task::spawn_blocking(move || {
            let result = reader.poll(interest);
            (reader, result)
        })
        .await
        else {
            return;
        };
        cursor = result.is_ok().then_some((current.epoch, next));
        let (status, changes) = match result {
            Ok(events) => (State::Listening, events),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
                (State::Missing, Changes::default())
            }
            Err(_) => (State::Unreadable, Changes::default()),
        };
        if changes.discontinuity
            || changes.afk.is_some()
            || changes.area.is_some()
            || !changes.offers.is_empty()
            || state != Some(status)
        {
            let batch = Batch {
                epoch: current.epoch,
                state: status,
                changes,
            };
            if sender.send(Reply::ClientLog(batch)).await.is_err() {
                return;
            }
            wake.ping();
            state = Some(status);
        }
        let delay = if status == State::Listening {
            350
        } else {
            3000
        };
        tokio::select! {
            changed = source.changed() => if changed.is_err() {return;},
            _ = tokio::time::sleep(Duration::from_millis(delay)) => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, io::Write};

    #[tokio::test]
    async fn adding_a_subscriber_preserves_the_existing_cursor_and_skips_its_own_history() {
        let temp = tempfile::tempdir().unwrap();
        let path = temp.path().join("logs/Client.txt");
        fs::create_dir(path.parent().unwrap()).unwrap();
        let mut log = fs::File::create(&path).unwrap();
        let (source, rx) = watch::channel(Some(Source {
            executable: temp.path().join("PathOfExile.exe"),
            epoch: 1,
            interest: Interest {
                afk: true,
                offers: false,
                area: false,
            },
        }));
        let (send, mut replies) = mpsc::channel(8);
        let (ping, _source) = retinue_ui::schedule::make_ping().unwrap();
        let task = tokio::spawn(listen(rx, send, ping));
        let header = "2026/12/19 00:00:00 11 abc [INFO Client 456]";
        tokio::time::timeout(Duration::from_secs(5),async {
            assert!(matches!(replies.recv().await, Some(Reply::ClientLog(_))));
            writeln!(log,"{header} : AFK mode is now OFF.\n{header} @From Ash: Hi, I would like to buy your Gold Ring in Standard").unwrap();
            source.send_modify(|s|s.as_mut().unwrap().interest.offers=true);
            let Some(Reply::ClientLog(next))=replies.recv().await else {panic!()};
            assert_eq!(next.changes.afk,Some(false));
            assert!(next.changes.offers.is_empty());
            writeln!(log,"{header} @From Ash: Hi, I would like to buy your Gold Ring in Standard").unwrap();
            loop {
                let Some(Reply::ClientLog(next))=replies.recv().await else {panic!()};
                if !next.changes.offers.is_empty() {break;}
            }
            drop(source);
            task.await.unwrap();
        }).await.unwrap();
    }

    #[tokio::test]
    async fn source_replacement_starts_at_eof_and_emits_only_matching_events() {
        let temp = tempfile::tempdir().unwrap();
        let path = temp.path().join("logs/Client.txt");
        fs::create_dir(path.parent().unwrap()).unwrap();
        let header = "2026/12/19 00:00:00 11 abc [INFO Client 456]";
        let offer = format!(
            "{header} @From Ash: Hi, I would like to buy your Gold Ring listed for 3 exalted in Standard (stash tab \"Sale\"; position: left 7, top 12)"
        );
        fs::write(&path, format!("{offer}\n")).unwrap();
        let source = |epoch| {
            Some(Source {
                executable: temp.path().join("PathOfExile.exe"),
                epoch,
                interest: Interest {
                    offers: true,
                    afk: true,
                    area: false,
                },
            })
        };
        let (tx, rx) = watch::channel(None);
        let (sender, mut replies) = mpsc::channel(4);
        let (ping, _source) = retinue_ui::schedule::make_ping().unwrap();
        let task = tokio::spawn(listen(rx, sender, ping));
        tokio::time::timeout(Duration::from_secs(5), async {
            tx.send_replace(source(1));
            let Some(Reply::ClientLog(first)) = replies.recv().await else {
                panic!()
            };
            assert_eq!(first.state, State::Listening);
            assert!(first.changes.offers.is_empty());
            let mut out = fs::File::options().append(true).open(&path).unwrap();
            writeln!(
                out,
                "{header} @From Other: normal chat\n{header} : AFK mode is now ON. Autoreply \"Back soon\"\n{offer}\n{header} : Ash has joined the area."
            )
            .unwrap();
            let Some(Reply::ClientLog(live)) = replies.recv().await else {
                panic!()
            };
            assert_eq!(live.epoch, 1);
            assert_eq!(live.changes.afk, Some(true));
            let [Event::Offer(trade), Event::Presence { player, here: true }] =
                live.changes.offers.as_slice()
            else {
                panic!()
            };
            assert_eq!(player, &trade.player);
            assert_eq!(trade.price.as_deref(), Some("3 exalted"));
            assert_eq!(trade.location.as_ref().unwrap().row, 12);
            tx.send_replace(source(2));
            let Some(Reply::ClientLog(next)) = replies.recv().await else {
                panic!()
            };
            assert_eq!(next.epoch, 2);
            assert!(next.changes.offers.is_empty());
            tx.send_replace(None);
            drop(tx);
            task.await.unwrap();
        })
        .await
        .unwrap();
    }
}
