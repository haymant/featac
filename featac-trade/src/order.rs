use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum OrderSide {
    Buy,
    Sell,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum OrderType {
    Market,
    Limit,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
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

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum OrderStatus {
    Pending,
    Submitted,
    Filled,
    PartiallyFilled,
    Rejected,
    Cancelled,
}

impl Order {
    pub fn market_buy(symbol: impl Into<String>, qty: f64) -> Self {
        Self {
            id: Uuid::new_v4(),
            symbol: symbol.into(),
            side: OrderSide::Buy,
            order_type: OrderType::Market,
            qty,
            limit_price: None,
            created_at: Utc::now(),
            status: OrderStatus::Pending,
            alpaca_order_id: None,
        }
    }

    pub fn market_sell(symbol: impl Into<String>, qty: f64) -> Self {
        Self {
            id: Uuid::new_v4(),
            symbol: symbol.into(),
            side: OrderSide::Sell,
            order_type: OrderType::Market,
            qty,
            limit_price: None,
            created_at: Utc::now(),
            status: OrderStatus::Pending,
            alpaca_order_id: None,
        }
    }
}
