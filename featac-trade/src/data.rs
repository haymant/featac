use crate::bar::Trade;
use crate::config::AlpacaConfig;
use anyhow::{Result, anyhow};
use chrono::Utc;
use futures::{SinkExt, StreamExt};
use serde::{Deserialize, Serialize};
use tokio_tungstenite::{connect_async, MaybeTlsStream, WebSocketStream};
use tokio_tungstenite::tungstenite::Message;
use tokio::net::TcpStream;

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
}

impl AlpacaDataClient {
    pub async fn connect(config: &AlpacaConfig, symbols: &[String]) -> Result<Self> {
        let (stream, response) = connect_async(&config.websocket_url).await?;

        tracing::info!("WebSocket connected: {:?}", response.status());

        let mut client = Self { stream };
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

        if let Some(Ok(Message::Text(text))) = self.stream.next().await {
            tracing::info!("Auth response: {}", text);
        }

        Ok(())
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
        while let Some(msg) = self.stream.next().await {
            match msg? {
                Message::Text(text) => {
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
                Message::Close(_) => {
                    tracing::warn!("WebSocket closed by server");
                    return Ok(None);
                }
                _ => {}
            }
        }
        Ok(None)
    }
}
