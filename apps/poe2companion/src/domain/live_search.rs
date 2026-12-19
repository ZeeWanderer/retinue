//! Local, one-message bridge for explicitly enabled live trade tabs.
use super::trade::Reply;
use futures_util::{SinkExt, StreamExt};
use retinue_ui::schedule::Ping;
use serde::{Deserialize, Serialize};
use std::time::Duration;
use tokio::{
    net::{TcpListener, TcpStream},
    sync::{mpsc, watch},
};
use tokio_tungstenite::{
    accept_hdr_async_with_config,
    tungstenite::{
        Message,
        handshake::server::{ErrorResponse, Request, Response},
        protocol::WebSocketConfig,
    },
};

const ADDRESS: &str = "127.0.0.1:37282";
const PATH: &str = "/retinue/poe2/listings";

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum Mode {
    #[default]
    Off,
    Silent,
    Sound,
}

impl Mode {
    pub fn next(self) -> Self {
        match self {
            Self::Off => Self::Silent,
            Self::Silent => Self::Sound,
            Self::Sound => Self::Off,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Off => "Alerts: off",
            Self::Silent => "Alerts: silent",
            Self::Sound => "Alerts: sound",
        }
    }
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Listings {
    pub key: String,
    pub count: u8,
}

fn extension_request(request: &Request) -> bool {
    let headers = request.headers();
    let Some(origin) = headers.get("origin").and_then(|o| o.to_str().ok()) else {
        return false;
    };
    let extension = origin
        .strip_prefix("chrome-extension://")
        .is_some_and(|id| id.len() == 32 && id.bytes().all(|c| (b'a'..=b'p').contains(&c)))
        || origin.strip_prefix("moz-extension://").is_some_and(|id| {
            id.len() == 36
                && id.bytes().enumerate().all(|(i, c)| {
                    if matches!(i, 8 | 13 | 18 | 23) {
                        c == b'-'
                    } else {
                        c.is_ascii_hexdigit()
                    }
                })
        });
    extension
        && request.uri().to_string() == PATH
        && headers.get("host").is_some_and(|host| host == ADDRESS)
        && headers.get_all("origin").iter().count() == 1
}

async fn receive(stream: TcpStream, keys: &[String], replies: &mpsc::Sender<Reply>, wake: &Ping) {
    let config = WebSocketConfig::default()
        .read_buffer_size(1024)
        .write_buffer_size(1024)
        .max_message_size(Some(128))
        .max_frame_size(Some(128));
    let Ok(mut socket) = accept_hdr_async_with_config(
        stream,
        |req: &Request, res: Response| {
            if extension_request(req) {
                Ok(res)
            } else {
                let mut denied = ErrorResponse::new(None);
                *denied.status_mut() = tokio_tungstenite::tungstenite::http::StatusCode::FORBIDDEN;
                Err(denied)
            }
        },
        Some(config),
    )
    .await
    else {
        return;
    };
    let Some(Ok(Message::Text(text))) = socket.next().await else {
        return;
    };
    let Ok(event) = serde_json::from_str::<Listings>(&text) else {
        return;
    };
    if !keys.contains(&event.key) || event.count > 100 {
        return;
    }
    // Count zero checks readiness without creating a visible notification.
    if event.count != 0 {
        if replies.try_send(Reply::Listings(event)).is_err() {
            return;
        }
        wake.ping();
    }
    let _ = socket.send(Message::text("ok")).await;
    let _ = socket.close(None).await;
}

pub(crate) async fn listen(
    mut active: watch::Receiver<Vec<String>>,
    replies: mpsc::Sender<Reply>,
    wake: Ping,
) {
    loop {
        let mut keys = active.borrow_and_update().clone();
        if keys.is_empty() {
            if active.changed().await.is_err() {
                return;
            }
            continue;
        }
        let listener = match TcpListener::bind(ADDRESS).await {
            Ok(listener) => listener,
            Err(error) => {
                eprintln!("poe2companion: Market alerts unavailable: {error}");
                if active.changed().await.is_err() {
                    return;
                }
                continue;
            }
        };
        while !keys.is_empty() {
            tokio::select! {
                changed = active.changed() => {
                    if changed.is_err() {return}
                    keys = active.borrow_and_update().clone();
                }
                result = listener.accept() => {
                    let Ok((stream,_)) = result else {return};
                    let _ = tokio::time::timeout(Duration::from_secs(1), receive(stream,&keys,&replies,&wake)).await;
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio_tungstenite::{client_async, tungstenite::client::IntoClientRequest};

    fn request(origin: &str) -> Request {
        let mut r = format!("ws://{ADDRESS}{PATH}")
            .into_client_request()
            .unwrap();
        r.headers_mut().insert("origin", origin.parse().unwrap());
        r
    }

    #[test]
    fn restricts_endpoint_to_browser_extension_origins_and_loopback_host() {
        let request = |origin| {
            let mut incoming = request(origin);
            *incoming.uri_mut() = PATH.parse().unwrap();
            incoming
        };
        let chrome = "chrome-extension://abcdefghijklmnopabcdefghijklmnop";
        let firefox = "moz-extension://e7efbdce-458d-4632-b1a8-f991deaed2fd";
        assert!(extension_request(&request(chrome)));
        assert!(extension_request(&request(firefox)));
        for origin in [
            "null",
            "https://pathofexile2.com",
            "http://localhost",
            "chrome-extension://bad",
            "moz-extension://bad",
        ] {
            assert!(!extension_request(&request(origin)));
        }
        let mut req = request(chrome);
        req.headers_mut()
            .insert("host", "example.org".parse().unwrap());
        assert!(!extension_request(&req));
        let mut req = request(chrome);
        *req.uri_mut() = "/other".parse().unwrap();
        assert!(!extension_request(&req));
    }

    #[tokio::test]
    #[ignore = "requires Playwright Chromium and the local browser bridge port"]
    async fn market_browser_round_trip() {
        use crate::domain::trade_site::TradeLanguage;
        let (_, key) = TradeLanguage::English
            .live("https://www.pathofexile.com/trade2/search/poe2/Trade%20League/ABC123")
            .unwrap();
        let listener = TcpListener::bind(ADDRESS).await.unwrap();
        let (send, mut rx) = mpsc::channel(8);
        let (wake, _source) = retinue_ui::schedule::make_ping().unwrap();
        let task = tokio::spawn(async move {
            let keys = [key];
            while let Ok((socket, _)) = listener.accept().await {
                receive(socket, &keys, &send, &wake).await;
            }
        });
        let mut node = tokio::process::Command::new("node");
        node.arg("../../tools/poe2-live/browser.test.mjs")
            .kill_on_drop(true);
        let status = tokio::time::timeout(Duration::from_secs(40), node.status())
            .await
            .unwrap()
            .unwrap();
        task.abort();
        assert!(status.success());
        assert!(matches!(rx.try_recv(), Ok(Reply::Listings(event)) if event.count==2));
        assert!(rx.try_recv().is_err());
    }

    #[tokio::test]
    async fn probes_and_invalid_payloads_cannot_generate_notifications() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let (send, mut rx) = mpsc::channel(1);
        let (wake, _source) = retinue_ui::schedule::make_ping().unwrap();
        let keys = ["a".repeat(64)];
        for (key, count, extra, accepted) in [
            ('a', 0, false, true),
            ('b', 1, false, false),
            ('a', 101, false, false),
            ('a', 2, true, false),
            ('a', 2, false, true),
        ] {
            let mut data = serde_json::json!({"key":key.to_string().repeat(64),"count":count});
            if extra {
                data["url"] = serde_json::json!("other")
            }
            let server = async {
                let (socket, _) = listener.accept().await.unwrap();
                receive(socket, &keys, &send, &wake).await;
            };
            let client = async {
                let conn = TcpStream::connect(listener.local_addr().unwrap())
                    .await
                    .unwrap();
                let (mut ws, _) = client_async(
                    request("chrome-extension://abcdefghijklmnopabcdefghijklmnop"),
                    conn,
                )
                .await
                .unwrap();
                ws.send(Message::text(data.to_string())).await.unwrap();
                assert_eq!(
                    matches!(ws.next().await,Some(Ok(Message::Text(s))) if s=="ok"),
                    accepted
                );
            };
            tokio::join!(server, client);
            if accepted && count > 0 {
                assert!(matches!(rx.try_recv(),Ok(Reply::Listings(l)) if l.count==2));
            } else {
                assert!(rx.try_recv().is_err());
            }
        }
    }
}
