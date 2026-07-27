use crate::config::AlpacaConfig;
use crate::order::{Order, OrderSide, OrderType, OrderStatus};
use anyhow::{Result, anyhow};
use reqwest::Client;
use serde::{Deserialize, Serialize};
use std::time::Duration;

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

        let response = self.client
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

    #[allow(dead_code)]
    pub async fn get_order_status(&self, alpaca_order_id: &str) -> Result<String> {
        let url = format!("{}/v2/orders/{}", self.config.base_url, alpaca_order_id);

        let response = self.client
            .get(&url)
            .header("APCA-API-KEY-ID", &self.config.api_key)
            .header("APCA-API-SECRET-KEY", &self.config.api_secret)
            .send()
            .await?;

        if response.status().is_success() {
            let order: AlpacaOrderResponse = response.json().await?;
            Ok(order.status)
        } else {
            Err(anyhow!("Failed to get order status"))
        }
    }
}
