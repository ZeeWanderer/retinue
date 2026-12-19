use std::io;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

use retinue_client::transport::Channel;
use retinue_protocol::poe2::SessionProgress;
use serde_json::{Value, json};
use tokio::net::UnixStream;

use crate::Sample;

const MAX_FRAME: usize = 128 * 1024;

#[derive(Clone, Copy, PartialEq)]
enum ChannelUse {
    Session,
    Trade,
    MarketExtended,
    Inspect,
}

pub struct Connection {
    channel: Channel,
    prediction: bool,
    market: bool,
    market_groups: bool,
    market_exchange: bool,
    market_links: bool,
    market_share: bool,
    profiles: bool,
    rates: bool,
    session_rates: bool,
    progress: bool,
}

impl Connection {
    pub async fn connect(path: &Path, mode: &str) -> io::Result<Self> {
        Self::connect_interfaces(path, mode, ChannelUse::Session).await
    }

    async fn connect_interfaces(path: &Path, mode: &str, usage: ChannelUse) -> io::Result<Self> {
        let trade = matches!(usage, ChannelUse::Trade | ChannelUse::MarketExtended);
        let stream =
            tokio::time::timeout(Duration::from_secs(2), UnixStream::connect(path)).await??;
        let mut connection = Self {
            // Stat catalogs and multi-offer exchange replies can exceed a normal trade frame.
            channel: Channel::new(
                stream,
                if usage == ChannelUse::MarketExtended {
                    4 * 1024 * 1024
                } else {
                    MAX_FRAME
                },
            ),
            prediction: false,
            market: false,
            market_groups: false,
            market_exchange: false,
            market_links: false,
            market_share: false,
            profiles: false,
            rates: false,
            session_rates: false,
            progress: false,
        };
        let mut hello = json!({"op":"hello", "id":1, "game":"poe2", "envelope":2,
            "transport":"protobuf",
            "interfaces":{"session":2,"native":1}, "features":[], "client":"poe2companion",
            "version":env!("CARGO_PKG_VERSION"), "pid":std::process::id(), "mode":mode});
        if trade {
            hello["interfaces"]["trade"] = json!(6);
            hello["features"] = json!([
                "trade.prediction",
                "trade.market",
                "trade.market.groups",
                "trade.market.exchange",
                "trade.market.links",
                "trade.market.share",
                "trade.rates",
                "trade.session.rates",
                "trade.profiles"
            ]);
        } else if usage == ChannelUse::Inspect {
            hello["features"] = json!(["item.inspect"]);
        } else {
            hello["features"] = json!(["session.progress"]);
        }
        let reply =
            tokio::time::timeout(Duration::from_secs(3), connection.request(&hello)).await??;
        if reply["ok"] != true
            || reply["compatible"] != true
            || reply["envelope"] != 2
            || reply["interfaces"]["session"] != 2
            || reply["interfaces"]["native"] != 1
            || reply["transport"] != "protobuf"
            || reply["game"] != "poe2"
            || (trade && reply["interfaces"]["trade"] != 6)
        {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                if trade {
                    "daemon contract mismatch: need envelope 2, native 1, poe2 session 2 and trade 6"
                } else {
                    "daemon contract mismatch: need envelope 2, native 1 and poe2 session 2"
                },
            ));
        }
        let enabled = |name: &str| {
            reply["features"]
                .as_array()
                .is_some_and(|features| features.iter().any(|f| f == name))
        };
        connection.prediction = enabled("trade.prediction");
        connection.market = enabled("trade.market");
        connection.market_groups = enabled("trade.market.groups");
        connection.market_exchange = enabled("trade.market.exchange");
        connection.market_share = enabled("trade.market.share");
        connection.rates = enabled("trade.rates");
        connection.session_rates = enabled("trade.session.rates");
        connection.profiles = enabled("trade.profiles");
        connection.market_links = enabled("trade.market.links");
        connection.progress = enabled("session.progress");
        if usage == ChannelUse::Inspect && !enabled("item.inspect") {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "The running daemon does not support Inspect",
            ));
        }
        connection.channel.enable_protobuf("poe2")?;
        Ok(connection)
    }

    pub async fn trade(path: &Path, mut request: Value) -> io::Result<Value> {
        let dataset = trade_dataset(&request)?.to_owned();
        let stats = dataset == "market_catalog" && request["include_stats"] == true;
        let exchange = matches!(dataset.as_str(), "exchange_catalog" | "exchange_search");
        let usage =
            if stats || exchange || matches!(dataset.as_str(), "market_link" | "market_share") {
                ChannelUse::MarketExtended
            } else {
                ChannelUse::Trade
            };
        let mut connection = Self::connect_interfaces(path, "overlay", usage).await?;
        if request.get("recipes").is_some() && !connection.profiles {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Custom Evaluate profiles require an updated daemon",
            ));
        }
        let supports_rates = if request.get("league").is_some() {
            connection.session_rates
        } else {
            connection.rates
        };
        if dataset == "trade_rates" && !supports_rates {
            return Ok(json!({"ok":true,"dataset":"trade_rates","data":{"rates":[]}}));
        }
        if dataset == "market_share" && !connection.market_share {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Market sharing requires an updated daemon",
            ));
        }
        if (dataset == "market_link"
            || (dataset == "market_search"
                && (request.get("min_price").is_some() || request.get("ungrouped").is_some())))
            && !connection.market_links
        {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Trade links and price ranges require an updated daemon",
            ));
        }
        if exchange && !connection.market_exchange {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Market Exchange requires an updated daemon",
            ));
        }
        let advanced = dataset == "market_search"
            && ["groups", "item_level", "rarity"]
                .iter()
                .any(|k| request.get(*k).is_some());
        if (stats || advanced) && !connection.market_groups {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Advanced Market filters require an updated daemon",
            ));
        }
        if request["op"] == "trade_predict" && !connection.prediction {
            return Ok(json!({"ok":true,"dataset":"trade_predict","data":{"estimate":null}}));
        }
        if matches!(dataset.as_str(), "market_catalog" | "market_search") && !connection.market {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "Market search requires an updated daemon",
            ));
        }
        request["id"] = json!(2);
        let reply =
            tokio::time::timeout(Duration::from_secs(45), connection.request(&request)).await??;
        if reply["ok"] == true && reply["dataset"] != dataset {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "invalid trade dataset",
            ));
        }
        Ok(reply)
    }

    pub async fn inspect(path: &Path, text: &str, await_catalog: bool) -> io::Result<Value> {
        let mut connection = Self::connect_interfaces(path, "overlay", ChannelUse::Inspect).await?;
        let request = json!({"op":"inspect_item","id":2,"text":text,"await_catalog":await_catalog});
        // Only the follow-up can wait for the daemon's 30 s catalog refresh.
        let timeout = Duration::from_secs(if await_catalog { 33 } else { 3 });
        let reply = tokio::time::timeout(timeout, connection.request(&request)).await??;
        if reply["ok"] == true && reply["dataset"] != "inspect_item" {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "invalid inspection dataset",
            ));
        }
        Ok(reply)
    }

    async fn request(&mut self, request: &Value) -> io::Result<Value> {
        self.channel.request(request).await
    }

    pub async fn publish(
        &mut self,
        sample: &Sample,
        reset: bool,
    ) -> io::Result<Option<SessionProgress>> {
        let id = sample
            .sequence
            .checked_add(1)
            .filter(|_| sample.sequence > 0)
            .ok_or_else(|| {
                io::Error::new(io::ErrorKind::InvalidInput, "invalid observation sequence")
            })?;
        let mut request = json!({"op":"publish", "id":id, "dataset":"session", "data":sample});
        if self.progress && reset {
            request["reset_progress"] = true.into();
        }
        let mut reply =
            tokio::time::timeout(Duration::from_secs(30), self.request(&request)).await??;
        if reply["ok"] != true {
            let kind = if matches!(
                reply["error"].as_str(),
                Some(
                    "invalid_session_sample"
                        | "unsupported_poe2_request"
                        | "unauthorized"
                        | "observer_required"
                        | "session_sequence_conflict"
                        | "stale_session_sample"
                )
            ) {
                io::ErrorKind::InvalidInput
            } else {
                io::ErrorKind::Other
            };
            return Err(io::Error::new(
                kind,
                "daemon rejected native session observation",
            ));
        }
        if reply["dataset"] != "session_published" || reply["data"]["revision"].as_u64().is_none() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "invalid session acknowledgement",
            ));
        }
        // An optional display projection cannot invalidate a committed observation.
        Ok(if self.progress {
            serde_json::from_value::<SessionProgress>(reply["data"]["progress"].take())
                .ok()
                .filter(|summary| summary.observed_at == Some(sample.observed_at))
        } else {
            None
        })
    }
}

fn trade_dataset(request: &Value) -> io::Result<&str> {
    match request["op"].as_str() {
        Some(
            op @ ("trade_item" | "trade_search" | "trade_fetch" | "trade_restore" | "trade_leagues"
            | "trade_predict" | "trade_rates" | "currency_asset" | "market_catalog"
            | "market_search" | "exchange_catalog" | "exchange_search" | "market_link"
            | "market_share"),
        ) => Ok(op),
        _ => Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid trade operation",
        )),
    }
}

pub struct Publisher {
    socket: PathBuf,
    mode: String,
    connection: Option<Connection>,
    ensured: bool,
}

impl Publisher {
    pub fn new(socket: PathBuf, mode: &str) -> Self {
        Self {
            socket,
            mode: mode.into(),
            connection: None,
            ensured: false,
        }
    }

    pub async fn publish(
        &mut self,
        sample: &Sample,
        reset: bool,
        stop: &AtomicBool,
    ) -> io::Result<Option<SessionProgress>> {
        let mut delay = Duration::from_millis(500);
        loop {
            let result = tokio::select! {
                result = async {
                    if self.connection.is_none() { self.connection = Some(Connection::connect(&self.socket, &self.mode).await?); }
                    self.connection.as_mut().unwrap().publish(sample, reset).await
                } => result,
                _ = cancelled(stop) => return Err(io::Error::new(io::ErrorKind::Interrupted, "publisher stopped")),
            };
            match result {
                Ok(progress) => {
                    self.ensured = false;
                    return Ok(progress);
                }
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::Unsupported
                            | io::ErrorKind::InvalidData
                            | io::ErrorKind::InvalidInput
                    ) =>
                {
                    return Err(error);
                }
                Err(error) => {
                    self.connection = None;
                    eprintln!(
                        "poe2companion: {error}; retrying observation {}",
                        sample.sequence
                    );
                    if !self.ensured
                        && matches!(
                            error.kind(),
                            io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused
                        )
                    {
                        match ensure_daemon(stop).await {
                            Ok(()) => self.ensured = true,
                            Err(error) if error.kind() == io::ErrorKind::Interrupted => {
                                return Err(error);
                            }
                            Err(error) => eprintln!("poe2companion: daemon ensure failed: {error}"),
                        }
                    }
                    tokio::select! {
                        _ = tokio::time::sleep(delay) => {},
                        _ = cancelled(stop) => return Err(io::Error::new(io::ErrorKind::Interrupted, "publisher stopped")),
                    }
                    delay = (delay * 2).min(Duration::from_secs(10));
                }
            }
        }
    }
}

async fn cancelled(stop: &AtomicBool) {
    while !stop.load(Ordering::Acquire) {
        tokio::time::sleep(Duration::from_millis(100)).await;
    }
}

async fn ensure_daemon(stop: &AtomicBool) -> io::Result<()> {
    let command = std::env::var_os("RETINUE_COMMAND")
        .map(PathBuf::from)
        .or_else(|| {
            retinue_client::executable_path().and_then(|exe| {
                exe.ancestors()
                    .map(|p| p.join("retinue"))
                    .find(|p| p.is_file())
            })
        })
        .unwrap_or_else(|| PathBuf::from("retinue"));
    let mut process = tokio::process::Command::new(command);
    process
        .args(["daemon", "ensure"])
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .kill_on_drop(true);
    for key in [
        "LD_PRELOAD",
        "LD_LIBRARY_PATH",
        "STEAM_RUNTIME",
        "STEAM_RUNTIME_LIBRARY_PATH",
    ] {
        process.env_remove(key);
    }
    let mut child = process.spawn()?;
    let result = tokio::select! {
        status = child.wait() => status,
        _ = tokio::time::sleep(Duration::from_secs(30)) => Err(io::Error::new(io::ErrorKind::TimedOut, "daemon ensure timed out")),
        _ = cancelled(stop) => Err(io::Error::new(io::ErrorKind::Interrupted, "publisher stopped")),
    };
    if result.is_err() {
        let _ = child.kill().await;
        let _ = child.wait().await;
    }
    let status = result?;
    if status.success() {
        Ok(())
    } else {
        Err(io::Error::other(format!(
            "retinue daemon ensure exited with {status}"
        )))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::net::UnixListener;

    async fn bootstrap(listener: UnixListener, native: bool) -> Channel {
        let (socket, _) = listener.accept().await.unwrap();
        let mut channel = Channel::new(socket, MAX_FRAME);
        let hello = channel.receive_request().await.unwrap();
        assert_eq!(hello["interfaces"]["native"], 1);
        assert_eq!(hello["game"], "poe2");
        assert_eq!(hello["transport"], "protobuf");
        let mut interfaces = json!({"session":2,"trade":6});
        if native {
            interfaces["native"] = 1.into();
        }
        channel
            .send(&json!({"id":1,"ok":true,"compatible":true,"envelope":2,
                "game":"poe2","transport":"protobuf","interfaces":interfaces,"features":[]}))
            .await
            .unwrap();
        if native {
            channel.enable_protobuf("poe2").unwrap();
        }
        channel
    }

    #[tokio::test]
    async fn native_interface_is_mandatory() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("daemon.sock");
        let listener = UnixListener::bind(&path).unwrap();
        let server = tokio::spawn(async move { bootstrap(listener, false).await });
        let result = Connection::connect(&path, "watch").await;
        assert!(matches!(result, Err(error) if error.kind() == io::ErrorKind::Unsupported));
        server.await.unwrap();
    }

    #[tokio::test]
    async fn json_transport_downgrade_is_rejected() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("daemon.sock");
        let listener = UnixListener::bind(&path).unwrap();
        let server = tokio::spawn(async move {
            let (socket, _) = listener.accept().await.unwrap();
            let mut channel = Channel::new(socket, MAX_FRAME);
            channel.receive_request().await.unwrap();
            channel
                .send(&json!({"id":1,"ok":true,"compatible":true,"envelope":2,
                "game":"poe2","transport":"json","interfaces":{"session":2,"native":1}}))
                .await
                .unwrap();
        });
        let result = Connection::connect(&path, "watch").await;
        assert!(matches!(result, Err(error) if error.kind() == io::ErrorKind::Unsupported));
        server.await.unwrap();
    }

    #[tokio::test]
    async fn hello_switches_to_typed_publication_and_failure() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("daemon.sock");
        let listener = UnixListener::bind(&path).unwrap();
        let server = tokio::spawn(async move {
            let mut channel = bootstrap(listener, true).await;
            let request = tokio::time::timeout(Duration::from_secs(3), channel.receive_request())
                .await
                .unwrap()
                .unwrap();
            assert_eq!(request["op"], "publish");
            assert_eq!(request["dataset"], "session");
            assert_eq!(request["id"], 2);
            assert_eq!(request["data"]["snapshot"], Value::Null);
            assert_eq!(request["data"]["error"], Value::Null);
            channel
                .send(&json!({"id":2,"ok":false,"error":"invalid_session_sample"}))
                .await
                .unwrap();
        });
        let mut connection = Connection::connect(&path, "watch").await.unwrap();
        let sample = Sample {
            stream: "test".into(),
            sequence: 1,
            observed_at: 1000,
            observation: crate::Observation::default(),
        };
        let error = connection.publish(&sample, false).await.unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput);
        server.await.unwrap();
    }

    #[tokio::test]
    async fn unnegotiated_prediction_keeps_typed_dataset() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("daemon.sock");
        let listener = UnixListener::bind(&path).unwrap();
        let server = tokio::spawn(async move { bootstrap(listener, true).await });
        let reply = Connection::trade(&path, json!({"op":"trade_predict"}))
            .await
            .unwrap();
        assert_eq!(reply["dataset"], "trade_predict");
        assert_eq!(reply["data"]["estimate"], Value::Null);
        server.await.unwrap();
    }

    #[test]
    fn trade_dataset_matches_operation() {
        for op in [
            "trade_item",
            "trade_search",
            "trade_fetch",
            "trade_restore",
            "trade_leagues",
            "trade_predict",
            "currency_asset",
        ] {
            assert_eq!(trade_dataset(&json!({"op":op})).unwrap(), op);
        }
        assert!(trade_dataset(&json!({"op":"get"})).is_err());
    }
}
