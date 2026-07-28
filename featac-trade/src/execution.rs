use crate::config::AlpacaConfig;
use anyhow::{Result, anyhow};
use chrono::{DateTime, Utc};
use reqwest::Client;
use serde::{Deserialize, Serialize};
use std::time::Duration;
use uuid::Uuid;

// ── Local order type (used only by Alpaca execution) ───────────────

#[derive(Debug, Clone)]
pub enum OrderSide {
    Buy,
    Sell,
}

#[derive(Debug, Clone)]
pub enum OrderType {
    Market,
    Limit,
}

#[derive(Debug, Clone)]
pub enum OrderStatus {
    Pending,
    Submitted,
    Filled,
    PartiallyFilled,
    Rejected,
    Cancelled,
}

#[derive(Debug, Clone)]
pub struct Order {
    pub id: Uuid,
    pub symbol: String,
    pub side: OrderSide,
    pub order_type: OrderType,
    pub qty: f64,
    pub limit_price: Option<f64>,
    pub created_at: DateTime<Utc>,
    pub status: OrderStatus,
    pub alpaca_order_id: Option<String>,
}

impl Order {
    /// Create a market order from a side string ("BUY" / "SELL").
    pub fn market(symbol: &str, side: &str, qty: f64) -> Self {
        let side_enum = match side.to_uppercase().as_str() {
            "BUY" => OrderSide::Buy,
            _ => OrderSide::Sell,
        };
        Self {
            id: Uuid::new_v4(),
            symbol: symbol.to_string(),
            side: side_enum,
            order_type: OrderType::Market,
            qty,
            limit_price: None,
            created_at: Utc::now(),
            status: OrderStatus::Pending,
            alpaca_order_id: None,
        }
    }
}

// ── Alpaca REST API types ──────────────────────────────────────────

#[derive(Debug, Serialize)]
struct AlpacaOrderRequest {
    symbol: String,
    qty: String,
    side: String,
    #[serde(rename = "type")]
    order_type: String,
    time_in_force: String,
}

#[derive(Debug, Deserialize)]
struct AlpacaOrderResponse {
    id: String,
    status: String,
    #[allow(dead_code)]
    symbol: String,
}

// ── Execution client ───────────────────────────────────────────────

pub struct AlpacaExecutionClient {
    client: Client,
    config: AlpacaConfig,
}

impl AlpacaExecutionClient {
    pub fn new(config: AlpacaConfig) -> Self {
        Self {
            client: Client::builder()
                .timeout(Duration::from_secs(15))
                .connect_timeout(Duration::from_secs(10))
                .build()
                .expect("Valid reqwest client"),
            config,
        }
    }

    pub async fn submit_order(&self, order: &mut Order) -> Result<()> {
        let side = match order.side {
            OrderSide::Buy => "buy",
            OrderSide::Sell => "sell",
        };

        let order_type = match order.order_type {
            OrderType::Market => "market",
            OrderType::Limit => "limit",
        };

        let request_body = AlpacaOrderRequest {
            symbol: order.symbol.clone(),
            qty: format!("{:.2}", order.qty),
            side: side.to_string(),
            order_type: order_type.to_string(),
            time_in_force: "day".to_string(),
        };

        let url = format!("{}/v2/orders", self.config.base_url);

        let response = self
            .client
            .post(&url)
            .header("APCA-API-KEY-ID", &self.config.api_key)
            .header("APCA-API-SECRET-KEY", &self.config.api_secret)
            .json(&request_body)
            .send()
            .await?;

        if response.status().is_success() {
            let alpaca_order: AlpacaOrderResponse = response.json().await?;
            order.alpaca_order_id = Some(alpaca_order.id.clone());
            order.status = OrderStatus::Submitted;
            tracing::info!("Order submitted: {} - Status: {}", alpaca_order.id, alpaca_order.status);
            Ok(())
        } else {
            let error_text = response.text().await?;
            order.status = OrderStatus::Rejected;
            Err(anyhow!("Order submission failed: {}", error_text))
        }
    }
}
