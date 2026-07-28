use crate::config::AlpacaConfig;
use anyhow::{Result, anyhow};
use chrono::{DateTime, Utc};
use futures::{SinkExt, StreamExt};
use serde::{Deserialize, Serialize};
use std::time::Duration;
use tokio::net::TcpStream;
use tokio::time::interval;
use tokio_tungstenite::tungstenite::Message;
use tokio_tungstenite::{connect_async, MaybeTlsStream, WebSocketStream};

// ── Trade type (was in crate::bar) ─────────────────────────────────

#[derive(Debug, Clone)]
pub struct Trade {
    pub symbol: String,
    pub price: f64,
    pub size: u64,
    pub timestamp: DateTime<Utc>,
}

#[derive(Debug, Clone, Serialize)]
struct AuthMessage {
    action: String,
    key: String,
    secret: String,
}

#[derive(Debug, Clone, Serialize)]
struct SubscribeMessage {
    action: String,
    trades: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(untagged)]
enum AlpacaMessage {
    Trade(AlpacaTrade),
    #[allow(dead_code)]
    Control(ControlMessage),
}

#[derive(Debug, Deserialize)]
struct AlpacaTrade {
    #[serde(rename = "T")]
    message_type: String,
    #[serde(rename = "S")]
    symbol: String,
    #[serde(rename = "p")]
    price: f64,
    #[serde(rename = "s")]
    size: u64,
    #[serde(rename = "t")]
    timestamp: String,
    #[serde(rename = "i")]
    #[allow(dead_code)]
    trade_id: u64,
    #[serde(rename = "x")]
    #[allow(dead_code)]
    exchange: String,
    #[serde(rename = "z")]
    #[allow(dead_code)]
    tape: String,
}

#[derive(Debug, Deserialize)]
#[allow(dead_code)]
struct ControlMessage {
    #[serde(rename = "T")]
    message_type: String,
    #[serde(default)]
    msg: Option<String>,
    #[serde(default)]
    code: Option<u64>,
}

pub struct AlpacaDataClient {
    stream: WebSocketStream<MaybeTlsStream<TcpStream>>,
    ping_interval: Duration,
}

impl AlpacaDataClient {
    pub async fn connect(
        config: &AlpacaConfig,
        symbols: &[String],
        ping_interval_secs: u64,
    ) -> Result<Self> {
        let (stream, response) = connect_async(&config.websocket_url).await?;

        tracing::info!("WebSocket connected: {:?}", response.status());

        let mut client = Self {
            stream,
            ping_interval: Duration::from_secs(ping_interval_secs),
        };
        client.authenticate(config).await?;
        client.subscribe_trades(symbols).await?;

        Ok(client)
    }

    async fn authenticate(&mut self, config: &AlpacaConfig) -> Result<()> {
        let auth = AuthMessage {
            action: "auth".to_string(),
            key: config.api_key.clone(),
            secret: config.api_secret.clone(),
        };

        let msg = Message::Text(serde_json::to_string(&auth)?);
        self.stream.send(msg).await?;

        // Alpaca responds with an array of messages
        if let Some(Ok(Message::Text(text))) = self.stream.next().await {
            tracing::info!("Auth response: {}", text);

            // Parse and verify auth was successful
            if let Ok(messages) = serde_json::from_str::<Vec<serde_json::Value>>(&text) {
                for msg in messages {
                    if let Some(msg_type) = msg.get("T").and_then(|v| v.as_str()) {
                        if msg_type == "success" {
                            tracing::info!("Alpaca WebSocket authentication successful");
                            return Ok(());
                        } else if msg_type == "error" {
                            let code = msg.get("code").and_then(|v| v.as_u64()).unwrap_or(0);
                            let error_msg = msg.get("msg").and_then(|v| v.as_str()).unwrap_or("unknown error");
                            return Err(anyhow!("Alpaca auth failed (code {}): {}", code, error_msg));
                        }
                    }
                }
            }
        }

        Err(anyhow!("No auth response received from Alpaca"))
    }

    async fn subscribe_trades(&mut self, symbols: &[String]) -> Result<()> {
        let sub = SubscribeMessage {
            action: "subscribe".to_string(),
            trades: symbols.to_vec(),
        };

        let msg = Message::Text(serde_json::to_string(&sub)?);
        self.stream.send(msg).await?;

        tracing::info!("Subscribed to trades for: {:?}", symbols);
        Ok(())
    }

    pub async fn next_trade(&mut self) -> Result<Option<Trade>> {
        let mut ping_ticker = interval(self.ping_interval);
        ping_ticker.tick().await; // allow the first tick to be immediate

        loop {
            tokio::select! {
                msg = self.stream.next() => {
                    match msg {
                        Some(Ok(Message::Text(text))) => {
                            if let Ok(messages) = serde_json::from_str::<Vec<AlpacaMessage>>(&text) {
                                for message in messages {
                                    if let AlpacaMessage::Trade(trade) = message {
                                        if trade.message_type == "t" {
                                            let timestamp = chrono::DateTime::parse_from_rfc3339(&trade.timestamp)
                                                .map(|dt| dt.with_timezone(&Utc))
                                                .unwrap_or_else(|_| Utc::now());

                                            return Ok(Some(Trade {
                                                symbol: trade.symbol,
                                                price: trade.price,
                                                size: trade.size,
                                                timestamp,
                                            }));
                                        }
                                    }
                                }
                            }
                        }
                        Some(Ok(Message::Close(_))) => {
                            tracing::warn!("WebSocket closed by server");
                            return Ok(None);
                        }
                        Some(Ok(Message::Ping(payload))) => {
                            // tungstenite auto-responds to pings, but we explicitly ack
                            if let Err(e) = self.stream.send(Message::Pong(payload)).await {
                                tracing::warn!("Failed to send pong: {}", e);
                            }
                        }
                        Some(Ok(Message::Pong(_))) => {
                            // peer responded to our ping; all good
                            tracing::trace!("Received pong from server");
                        }
                        Some(Ok(_)) => {} // ignore other message types
                        Some(Err(e)) => return Err(e.into()),
                        None => return Ok(None),
                    }
                }
                _ = ping_ticker.tick() => {
                    tracing::trace!("Sending keepalive ping");
                    if let Err(e) = self.stream.send(Message::Ping(vec![])).await {
                        tracing::warn!("Failed to send ping: {}", e);
                        return Err(e.into());
                    }
                }
            }
        }
    }
}
