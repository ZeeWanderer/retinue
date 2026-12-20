use super::offers::ledger::Request as SessionRates;
use crate::data::evaluation::{
    Estimate, Evaluation, Inspection, ListingPage, ListingRate, MarketCatalog, RateRequest,
    Restoration, Results,
};
use crate::data::market_link::MarketLink;
use retinue_client::{paths::Paths, reload};
use serde_json::Value;
use std::{
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread::{self, JoinHandle},
    time::Duration,
};
use tokio::sync::{Notify, mpsc, watch};

#[derive(Clone)]
pub enum Job {
    Copy(u64, Option<u32>),
    Evaluate(u64, String, Vec<Value>),
    Catalog { id: u64, include_stats: bool },
    StashBases(u64),
    SessionRates(SessionRates),
    ExchangeCatalog(u64),
    Link(u64, Value),
    Inspect(u64, String),
    Search(u64, Value),
    Restore(u64, Value, bool),
    Fetch(u64, Value),
    Predict(u64, Value),
}
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub enum ItemMiss {
    Empty,
    Unrecognized,
}

pub enum Reply {
    ClientLog(super::client_log::Batch),
    Listings(super::live_search::Listings),
    Currencies(
        super::currency::Request,
        std::collections::BTreeMap<String, super::currency::Icon>,
    ),
    Copied(u64, String),
    ItemMiss(u64, ItemMiss),
    Evaluated(u64, Evaluation),
    Catalog(u64, MarketCatalog),
    StashBases(u64, Option<super::offers::stash::Bases>),
    Link(u64, Result<Box<MarketLink>, String>),
    Inspected(u64, Inspection),
    Searched(u64, Results),
    Restored(u64, Restoration, bool),
    Fetched(u64, ListingPage),
    Rates(RateRequest, Vec<ListingRate>),
    SessionRates(SessionRates, Vec<ListingRate>),
    Predicted(u64, Result<Option<Estimate>, String>),
    Error(u64, String, u64),
}
pub struct Worker {
    send: mpsc::Sender<Job>,
    listings: watch::Sender<Option<Job>>,
    generation: u64,
    capture: mpsc::Sender<Job>,
    browser: mpsc::Sender<(String, reload::Interaction)>,
    prediction: watch::Sender<Option<(u64, Value)>>,
    lookup: watch::Sender<Option<Job>>,
    pub budget: watch::Receiver<Option<super::budget::Snapshot>>,
    pub currencies: watch::Sender<super::currency::Request>,
    pub note_images: mpsc::Sender<super::notes::Request>,
    pub rates: watch::Sender<Option<RateRequest>>,
    pub live_searches: watch::Sender<Vec<String>>,
    pub client_log: watch::Sender<Option<super::client_log::Source>>,
    pub offer_sounds: mpsc::Sender<super::offers::audio::Cue>,
    pub receive: mpsc::Receiver<Reply>,
    stop: Arc<AtomicBool>,
    stopped: Arc<Notify>,
    thread: Option<JoinHandle<()>>,
}

impl Worker {
    pub fn start(wake: retinue_ui::schedule::Ping) -> Result<Self, String> {
        let (send, mut jobs) = mpsc::channel(4);
        let (listings, listing_requests) = watch::channel(None);
        let (capture, mut copies) = mpsc::channel(1);
        let (browser, mut links) = mpsc::channel(1);
        let (prediction, mut predictions) = watch::channel::<Option<(u64, Value)>>(None);
        let (lookup, mut requests) = watch::channel::<Option<Job>>(None);
        let (budget_updates, budget) = watch::channel(None);
        let (currencies, currency_requests) = watch::channel(super::currency::Request::default());
        let (note_images, images) = mpsc::channel(2);
        let (rates, mut rate_requests) = watch::channel::<Option<RateRequest>>(None);
        let (client_log, log_source) = watch::channel(None);
        let (live_searches, registrations) = watch::channel(Vec::new());
        let (offer_sounds, sounds) = mpsc::channel(2);
        let (replies, receive) = mpsc::channel(4);
        let stop = Arc::new(AtomicBool::new(false));
        let stopping = stop.clone();
        let stopped = Arc::new(Notify::new());
        let stop_notice = stopped.clone();
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|e| e.to_string())?;
        let thread = thread::Builder::new()
            .name("poe2-evaluate-requests".into())
            .spawn(move || {
                runtime.block_on(async move {
                    let currency_task = tokio::spawn(super::currency::run(currency_requests, replies.clone(), wake.clone()));
                    let image_task = tokio::spawn(super::notes::load_images(images, wake.clone()));
                    let sound_task=tokio::spawn(super::offers::audio::run(sounds,log_source.clone()));
                    let live_task = tokio::spawn(super::live_search::listen(registrations, replies.clone(), wake.clone()));
                    let log_task = tokio::spawn(super::client_log::listen(log_source, replies.clone(), wake.clone()));
                    let listing_task = tokio::spawn(listen_listings(listing_requests, {
                        let deps = (stopping.clone(), replies.clone(), budget_updates.clone(), wake.clone());
                        move |job| respond(job, deps.0.clone(), deps.1.clone(), deps.2.clone(), deps.3.clone())
                    }));
                    let mut tasks = tokio::task::JoinSet::new();
                    let mut captures = tokio::task::JoinSet::new();
                    let mut opening = tokio::task::JoinSet::new();
                    let mut estimates = tokio::task::JoinSet::new();
                    let mut comparisons = tokio::task::JoinSet::new();
                    let mut lookups = tokio::task::JoinSet::new();
                    loop {
                        tokio::select! {
                            _ = stop_notice.notified() => break,
                            Some(_) = tasks.join_next(), if !tasks.is_empty() => {},
                            Some(_) = captures.join_next(), if !captures.is_empty() => {},
                            Some(_) = opening.join_next(), if !opening.is_empty() => {},
                            link = links.recv(), if opening.is_empty() => {
                                let Some((url, hold)) = link else { break; };
                                opening.spawn(open_link(url, hold));
                            }
                            Some(_) = estimates.join_next(), if !estimates.is_empty() => {},
                            Some(_) = comparisons.join_next(), if !comparisons.is_empty() => {},
                            changed = rate_requests.changed() => {
                                if changed.is_err() { break; }
                                comparisons.abort_all();
                                if let Some(request) = rate_requests.borrow_and_update().clone() {
                                    comparisons.spawn(compare(request, replies.clone(), wake.clone()));
                                }
                            }
                            Some(_) = lookups.join_next(), if !lookups.is_empty() => {},
                            changed = requests.changed() => {
                                if changed.is_err() { break; }
                                lookups.abort_all();
                                let latest = requests.borrow_and_update().clone();
                                if let Some(job) = latest {
                                    lookups.spawn(respond(job, stopping.clone(), replies.clone(), budget_updates.clone(), wake.clone()));
                                }
                            }
                            changed = predictions.changed() => {
                                if changed.is_err() { break; }
                                estimates.abort_all();
                                let latest = predictions.borrow_and_update().clone();
                                if let Some((id, request)) = latest {
                                    estimates.spawn(respond(Job::Predict(id, request), stopping.clone(), replies.clone(), budget_updates.clone(), wake.clone()));
                                }
                            }
                            job = copies.recv(), if captures.is_empty() => {
                                let Some(job) = job else { break; };
                                captures.spawn(respond(job, stopping.clone(), replies.clone(), budget_updates.clone(), wake.clone()));
                            }
                            job = jobs.recv(), if tasks.len() < 2 => {
                                let Some(job) = job else { break; };
                                tasks.spawn(respond(job, stopping.clone(), replies.clone(), budget_updates.clone(), wake.clone()));
                            }
                        }
                    }
                    tasks.abort_all();
                    listing_task.abort();
                    let _ = listing_task.await;
                    comparisons.shutdown().await;
                    opening.shutdown().await;
                    currency_task.abort();
                    log_task.abort();
                    live_task.abort();
                    sound_task.abort();
                    image_task.abort();
                    let _ = currency_task.await;
                    estimates.abort_all();
                    lookups.abort_all();
                    while tasks.join_next().await.is_some() {}
                    while estimates.join_next().await.is_some() {}
                    while lookups.join_next().await.is_some() {}
                    while captures.join_next().await.is_some() {}
                });
                runtime.shutdown_timeout(Duration::from_secs(3));
            })
            .map_err(|e| e.to_string())?;
        Ok(Self {
            send,
            listings,
            generation: 0,
            capture,
            browser,
            prediction,
            lookup,
            budget,
            currencies,
            note_images,
            rates,
            client_log,
            live_searches,
            offer_sounds,
            receive,
            stop,
            stopped,
            thread: Some(thread),
        })
    }
    pub fn open(&self, url: String, hold: reload::Interaction) -> Result<(), String> {
        self.browser
            .try_send((url, hold))
            .map_err(|_| "Could not queue browser request".into())
    }

    pub fn retain_listings(&mut self, generation: u64) {
        if self.generation == generation {
            return;
        }
        self.generation = generation;
        self.listings
            .send_if_modified(|slot| retire_listings(slot, generation));
    }

    pub fn submit(&self, job: Job) -> Result<(), String> {
        if matches!(job, Job::Search(..) | Job::Fetch(..)) {
            return self
                .listings
                .send(Some(job))
                .map_err(|_| "Listing worker stopped".into());
        }
        // Local lookups supersede one another and never queue behind HTTP searches.
        if matches!(job, Job::Inspect(..) | Job::Restore(..)) {
            return self
                .lookup
                .send(Some(job))
                .map_err(|_| "Item worker stopped".into());
        }
        if let Job::Predict(id, request) = job {
            return self
                .prediction
                .send(Some((id, request)))
                .map_err(|_| "Evaluate worker stopped".into());
        }
        let send = if matches!(job, Job::Copy(..)) {
            &self.capture
        } else {
            &self.send
        };
        send.try_send(job)
            .map_err(|_| "Evaluate worker is busy; try again".into())
    }
}
impl Drop for Worker {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        self.stopped.notify_one();
        self.receive.close();
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

fn retire_listings(slot: &mut Option<Job>, generation: u64) -> bool {
    if matches!(slot, Some(Job::Search(id, _) | Job::Fetch(id, _)) if *id != generation) {
        *slot = None;
        return true;
    }
    false
}

// The model only requests the next page after accepting the previous one.
// Replacing this slot cancels local dispatch/backoff, not work at the daemon.
async fn listen_listings<F: std::future::Future<Output = ()>>(
    mut requests: watch::Receiver<Option<Job>>,
    mut run: impl FnMut(Job) -> F,
) {
    loop {
        let job = requests.borrow_and_update().clone();
        if let Some(job) = job {
            tokio::select! {
                biased;
                change = requests.changed() => {
                    if change.is_err() { return; }
                    continue;
                }
                _ = run(job) => {}
            }
        }
        if requests.changed().await.is_err() {
            return;
        }
    }
}

async fn compare(
    request: RateRequest,
    replies: mpsc::Sender<Reply>,
    wake: retinue_ui::schedule::Ping,
) {
    let path = Paths::from_env().daemon_socket().to_owned();
    let payload = serde_json::json!({"op":"trade_rates", "search_id":request.search_id,
        "currencies": request.currencies});
    // Missing or unavailable quotes leave the original listings usable.
    let Ok(mut reply) = crate::Connection::trade(&path, payload).await else {
        return;
    };
    if reply["ok"] == true
        && let Ok(rates) = serde_json::from_value(reply["data"]["rates"].take())
        && replies.send(Reply::Rates(request, rates)).await.is_ok()
    {
        wake.ping();
    }
}

async fn respond(
    job: Job,
    cancel: Arc<AtomicBool>,
    replies: mpsc::Sender<Reply>,
    budget: watch::Sender<Option<super::budget::Snapshot>>,
    wake: retinue_ui::schedule::Ping,
) {
    let reply = if let Job::Inspect(id, text) = job {
        let path = Paths::from_env().daemon_socket().to_owned();
        Some(match inspect(&path, &text, false).await {
            Ok(Some(mut details))
                if details.item.waystone_catalog.as_deref() == Some("loading") =>
            {
                if replies
                    .send(Reply::Inspected(id, details.clone()))
                    .await
                    .is_err()
                {
                    return;
                }
                wake.ping();
                let checked = inspect(&path, &text, true)
                    .await
                    .ok()
                    .flatten()
                    .unwrap_or_else(|| {
                        details.item.waystone_catalog = Some("unavailable".into());
                        details
                    });
                Reply::Inspected(id, checked)
            }
            Ok(Some(details)) => Reply::Inspected(id, details),
            Ok(None) => Reply::ItemMiss(id, ItemMiss::Unrecognized),
            Err(reason) => Reply::Error(id, reason, 0),
        })
    } else {
        perform(job, cancel, &budget).await
    };
    if let Some(reply) = reply {
        if replies.send(reply).await.is_ok() {
            wake.ping();
        }
    }
}

fn rejected_item(reply: &Value) -> bool {
    reply["ok"] == false && reply["error"]["reason"] == "invalid_item_text"
}

async fn inspect(
    path: &std::path::Path,
    text: &str,
    wait: bool,
) -> Result<Option<Inspection>, String> {
    let reply = crate::Connection::inspect(path, text, wait)
        .await
        .map_err(|e| e.to_string())?;
    if rejected_item(&reply) {
        return Ok(None);
    }
    if reply["ok"] != true {
        return Err("Unable to inspect this item".into());
    }
    serde_json::from_value(reply["data"].clone())
        .map(Some)
        .map_err(|e| format!("Invalid inspection: {e}"))
}

// Browser handoffs outlive the item panel and must not queue behind HTTP searches.
async fn open_link(url: String, _hold: reload::Interaction) {
    if !(super::trade_site::is_trade_url(&url)
        || url.starts_with("https://poe2wiki.net/index.php?search="))
    {
        return;
    }
    tokio::time::sleep(Duration::from_millis(100)).await;
    let mut command = tokio::process::Command::new("xdg-open");
    command
        .arg(url)
        .kill_on_drop(true)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null());
    if let Ok(mut child) = command.spawn()
        && tokio::time::timeout(Duration::from_secs(15), child.wait())
            .await
            .is_err()
    {
        let _ = child.kill().await;
        let _ = child.wait().await;
    }
}

async fn perform(
    job: Job,
    cancel: Arc<AtomicBool>,
    budget: &watch::Sender<Option<super::budget::Snapshot>>,
) -> Option<Reply> {
    let requested = matches!(&job, Job::Restore(_, _, true));
    if let Job::SessionRates(request) = job {
        let path = Paths::from_env().daemon_socket().to_owned();
        let payload = serde_json::json!({"op":"trade_rates","league":request.league,"currencies":request.currencies});
        let rates = trade_request(&path, payload)
            .await
            .ok()
            .filter(|r| r["ok"] == true)
            .and_then(|mut r| serde_json::from_value(r["data"]["rates"].take()).ok())
            .unwrap_or_default();
        return Some(Reply::SessionRates(request, rates));
    }
    if let Job::Predict(id, request) = job {
        let path = Paths::from_env().daemon_socket().to_owned();
        let result = match trade_request(&path, request).await {
            Ok(reply) if reply["ok"] == true => {
                serde_json::from_value(reply["data"]["estimate"].clone())
                    .map_err(|e| format!("Invalid prediction response: {e}"))
            }
            Ok(reply) => Err(error_message(&reply)),
            Err(error) => Err(error.to_string()),
        };
        return Some(Reply::Predicted(id, result));
    }
    let (id, request, operation) = match job {
        Job::Copy(id, pid) => {
            tokio::time::sleep(Duration::from_millis(100)).await;
            return Some(
                match tokio::task::spawn_blocking(move || {
                    retinue_ui::clipboard::copy_from_game("steam_app_2694490", pid, &cancel)
                })
                .await
                {
                    Ok(Ok(None)) => Reply::ItemMiss(id, ItemMiss::Empty),
                    Ok(Ok(Some(text))) => match validate_item_text(text) {
                        Ok(text) => Reply::Copied(id, text),
                        Err(_) => Reply::ItemMiss(id, ItemMiss::Unrecognized),
                    },
                    Ok(Err(error)) => Reply::Error(id, error, 0),
                    Err(error) => Reply::Error(id, error.to_string(), 0),
                },
            );
        }
        Job::Evaluate(id, text, recipes) => {
            let mut request = serde_json::json!({"op":"trade_item","text":text,"exchange":true});
            if !recipes.is_empty() {
                request["recipes"] = Value::Array(recipes);
            }
            (id, request, "item")
        }
        Job::ExchangeCatalog(id) => (id, serde_json::json!({"op":"exchange_catalog"}), "catalog"),
        Job::StashBases(id) => (
            id,
            serde_json::json!({"op":"market_catalog","include_stats":false}),
            "stash_bases",
        ),
        Job::Catalog { id, include_stats } => (
            id,
            serde_json::json!({"op":"market_catalog","include_stats":include_stats}),
            "catalog",
        ),
        Job::Link(id, request) => (id, request, "link"),
        Job::Search(id, request) => (id, request, "search"),
        Job::Restore(id, request, _) => (id, request, "restore"),
        Job::Fetch(id, request) => (id, request, "fetch"),
        Job::Predict(..) | Job::Inspect(..) | Job::SessionRates(_) => unreachable!(),
    };
    let path = Paths::from_env().daemon_socket().to_owned();
    let reply = trade_request(&path, request).await;
    if let Ok(reply) = &reply {
        let key = if reply["ok"] == true { "data" } else { "error" };
        if let Ok(snapshot) =
            serde_json::from_value::<super::budget::Snapshot>(reply[key]["rate_budget"].clone())
        {
            budget.send_if_modified(|current| {
                if current
                    .as_ref()
                    .is_some_and(|old| old.observed_at_ms > snapshot.observed_at_ms)
                {
                    return false;
                }
                *current = Some(snapshot);
                true
            });
        }
    }
    if operation == "stash_bases" {
        // A failed optional lookup must not invalidate a simultaneous Evaluate request.
        let bases = reply
            .ok()
            .filter(|r| r["ok"] == true)
            .and_then(|mut r| serde_json::from_value(r["data"]["items"].take()).ok())
            .and_then(super::offers::stash::Bases::from_items);
        return Some(Reply::StashBases(id, bases));
    }
    if operation == "link" {
        let result = match reply {
            Ok(mut reply) if reply["ok"] == true => serde_json::from_value(reply["data"].take())
                .map_err(|_| "Invalid trade link response".to_string()),
            Ok(reply) => Err(error_message(&reply)),
            Err(error) => Err(error.to_string()),
        };
        return Some(Reply::Link(id, result));
    }
    Some(match reply {
        Err(error) => Reply::Error(id, error.to_string(), 0),
        Ok(reply) if operation == "item" && rejected_item(&reply) => {
            Reply::ItemMiss(id, ItemMiss::Unrecognized)
        }
        Ok(reply) if reply["ok"] != true => Reply::Error(
            id,
            error_message(&reply),
            reply["error"]["retry_after_seconds"].as_u64().unwrap_or(0),
        ),
        Ok(reply) => {
            let data = reply["data"].clone();
            match operation {
                "item" => serde_json::from_value(data).map(|e| Reply::Evaluated(id, e)),
                "catalog" => serde_json::from_value(data).map(|c| Reply::Catalog(id, c)),
                "fetch" => serde_json::from_value(data).map(|r| Reply::Fetched(id, r)),
                "restore" => {
                    serde_json::from_value(data).map(|r| Reply::Restored(id, r, requested))
                }
                _ => serde_json::from_value(data).map(|r| Reply::Searched(id, r)),
            }
            .unwrap_or_else(|e| Reply::Error(id, format!("Invalid trade response: {e}"), 0))
        }
    })
}

async fn trade_request(path: &std::path::Path, request: Value) -> std::io::Result<Value> {
    let deadline = tokio::time::Instant::now() + Duration::from_secs(45);
    loop {
        let reply =
            tokio::time::timeout_at(deadline, crate::Connection::trade(path, request.clone()))
                .await??;
        if reply["error"]["reason"] != "trade_busy" && reply["error"]["reason"] != "prediction_busy"
        {
            return Ok(reply);
        }
        tokio::time::timeout_at(deadline, tokio::time::sleep(Duration::from_secs(1))).await?;
    }
}

fn error_message(reply: &Value) -> String {
    let error = &reply["error"];
    error
        .as_str()
        .or_else(|| error["message"].as_str())
        .or_else(|| error["reason"].as_str())
        .unwrap_or("Trade request failed")
        .replace('_', " ")
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_client::transport::Channel;
    use retinue_protocol::{encode_value, wire};
    use serde_json::json;
    use tokio::net::UnixListener;

    #[tokio::test]
    async fn only_current_listings_can_start_or_retry() {
        let (send, rx) = watch::channel(None);
        let (tx, mut events) = mpsc::unbounded_channel();
        send.send(Some(Job::Search(1, Value::Null))).unwrap();
        send.send(Some(Job::Search(2, Value::Null))).unwrap();
        let gate = std::sync::Arc::new(tokio::sync::Notify::new());
        let release = gate.clone();
        let worker = tokio::spawn(listen_listings(rx, move |job| {
            let gate = gate.clone();
            let tx = tx.clone();
            async move {
                let (Job::Search(id, _) | Job::Fetch(id, _)) = job else {
                    unreachable!()
                };
                tx.send(id).unwrap();
                gate.notified().await;
                tx.send(id + 100).unwrap();
            }
        }));
        assert_eq!(events.recv().await, Some(2));
        assert!(send.send_if_modified(|slot| retire_listings(slot, 3)));
        send.send(Some(Job::Search(3, Value::Null))).unwrap();
        assert_eq!(events.recv().await, Some(3));
        assert!(!send.send_if_modified(|slot| retire_listings(slot, 3)));
        release.notify_one();
        assert_eq!(events.recv().await, Some(103));
        send.send(Some(Job::Fetch(3, Value::Null))).unwrap();
        assert_eq!(events.recv().await, Some(3));
        assert!(send.send_if_modified(|slot| retire_listings(slot, 4)));
        drop(send);
        worker.await.unwrap();
        assert_eq!(events.recv().await, None);
    }

    #[tokio::test]
    async fn busy_retries_but_upstream_cooldowns_are_returned() {
        for reason in [
            "trade_busy",
            "prediction_busy",
            "rate_limited",
            "upstream_unavailable",
        ] {
            let directory = tempfile::tempdir().unwrap();
            let path = directory.path().join("daemon.sock");
            let listener = UnixListener::bind(&path).unwrap();
            let server = tokio::spawn(async move {
                let attempts = if reason.ends_with("_busy") { 2 } else { 1 };
                for attempt in 0..attempts {
                    let (socket, _) = listener.accept().await.unwrap();
                    let mut channel = Channel::new(socket, 128 * 1024);
                    channel.receive_request().await.unwrap();
                    let hello = json!({"id":1,"ok":true,"compatible":true,"envelope":2,
                        "game":"poe2","transport":"protobuf","interfaces":{"session":2,"trade":6,"native":1}});
                    channel.send(&hello).await.unwrap();
                    channel.enable_protobuf("poe2").unwrap();
                    let request = channel.receive_request().await.unwrap();
                    assert_eq!(request["op"], "trade_leagues");
                    if attempt == 0 {
                        channel.send(&json!({"id":2,"ok":false,"error":{"reason":reason,"retry_after_seconds":30}})).await.unwrap();
                    } else {
                        let type_name = "retinue.poe2.v1.TradeLeagues";
                        channel
                            .send_packet(&wire::Packet {
                                body: Some(wire::packet::Body::Reply(wire::DataReply {
                                    id: 2,
                                    dataset: "trade_leagues".into(),
                                    type_name: type_name.into(),
                                    payload: encode_value(type_name, json!({"leagues":[]}))
                                        .unwrap()
                                        .into(),
                                })),
                            })
                            .await
                            .unwrap();
                    }
                }
            });
            let reply = tokio::time::timeout(
                Duration::from_secs(5),
                trade_request(&path, json!({"op":"trade_leagues"})),
            )
            .await
            .unwrap()
            .unwrap();
            if reason.ends_with("_busy") {
                assert_eq!(reply["ok"], true);
            } else {
                assert_eq!(reply["error"]["reason"], reason);
                assert_eq!(reply["error"]["retry_after_seconds"], 30);
            }
            server.await.unwrap();
        }
    }

    #[test]
    fn only_parser_rejections_are_item_misses() {
        assert!(rejected_item(
            &json!({"ok":false, "error":{"reason":"invalid_item_text"}})
        ));
        for reason in [
            "feature_not_negotiated",
            "trade_rate_limited",
            "invalid_trade_response",
        ] {
            assert!(!rejected_item(
                &json!({"ok":false,"error":{"reason":reason}})
            ));
        }
        assert!(!rejected_item(&json!({"ok":true,"data":{}})));
    }

    #[test]
    fn shutdown_cancels_copy_and_joins_before_returning() {
        let (wake, _source) = retinue_ui::schedule::make_ping().unwrap();
        let worker = Worker::start(wake).unwrap();
        worker.submit(Job::Copy(1, None)).unwrap();
        let start = std::time::Instant::now();
        drop(worker);
        assert!(start.elapsed() < Duration::from_secs(5));
    }

    #[tokio::test]
    async fn browser_handoff_protects_the_click_until_completion() {
        let gate = reload::Gate::default();
        let stopping = AtomicBool::new(false);
        let panel = gate.try_interaction().unwrap();
        let pending = open_link(String::new(), gate.try_interaction().unwrap());
        gate.request();
        drop(panel);
        assert!(!gate.quiesce_if_idle(true, &stopping));
        pending.await;
        assert!(gate.quiesce_if_idle(true, &stopping));
    }

    #[tokio::test]
    async fn cancelled_copy_does_not_read_the_desktop() {
        let (budget, _) = watch::channel(None);
        let reply = perform(Job::Copy(7, None), Arc::new(AtomicBool::new(true)), &budget).await;
        assert!(
            matches!(reply, Some(Reply::Error(7, message, 0)) if message == "item copy cancelled")
        );
    }
}

pub fn validate_item_text(text: String) -> Result<String, String> {
    if text.len() > 32 * 1024
        || text.contains('\0')
        || !text
            .lines()
            .take(3)
            .any(|line| line.starts_with("Rarity: "))
        || !text.contains("--------")
    {
        return Err("clipboard does not contain supported item text".into());
    }
    Ok(text)
}
