use crate::execution::Order;
use anyhow::Result;
use chrono::{DateTime, Utc};
use sqlx::{SqlitePool, sqlite::SqliteConnectOptions};
use std::str::FromStr;
use uuid::Uuid;

// ── Stored types (serialised to SQLite) ────────────────────────────

#[derive(Debug, Clone)]
pub struct StoredOrder {
    pub id: Uuid,
    pub symbol: String,
    pub side: String,
    pub order_type: String,
    pub qty: f64,
    pub limit_price: Option<f64>,
    pub created_at: DateTime<Utc>,
    pub status: String,
    pub alpaca_order_id: Option<String>,
}

impl From<&Order> for StoredOrder {
    fn from(o: &Order) -> Self {
        Self {
            id: o.id,
            symbol: o.symbol.clone(),
            side: format!("{:?}", o.side),
            order_type: format!("{:?}", o.order_type),
            qty: o.qty,
            limit_price: o.limit_price,
            created_at: o.created_at,
            status: format!("{:?}", o.status),
            alpaca_order_id: o.alpaca_order_id.clone(),
        }
    }
}

#[derive(Debug, Clone)]
pub struct StoredSignal {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
    pub signal_type: String,
    pub confidence: f64,
    pub metadata: String,
}

// ── Storage (orders + signals only; features live in DuckDB) ───────

pub struct Storage {
    pool: SqlitePool,
}

impl Storage {
    pub async fn new(db_path: &str) -> Result<Self> {
        let options = SqliteConnectOptions::from_str(&format!("sqlite://{}", db_path))?
            .create_if_missing(true);

        let pool = SqlitePool::connect_with(options).await?;

        // Only orders and signals tables — features stay in DuckDB
        sqlx::query(
            r#"
            CREATE TABLE IF NOT EXISTS orders (
                id TEXT PRIMARY KEY,
                symbol TEXT NOT NULL,
                side TEXT NOT NULL,
                order_type TEXT NOT NULL,
                qty REAL NOT NULL,
                limit_price REAL,
                created_at TEXT NOT NULL,
                status TEXT NOT NULL,
                alpaca_order_id TEXT
            )
            "#,
        )
        .execute(&pool)
        .await?;

        sqlx::query(
            r#"
            CREATE TABLE IF NOT EXISTS signals (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                symbol TEXT NOT NULL,
                timestamp TEXT NOT NULL,
                signal_type TEXT NOT NULL,
                confidence REAL NOT NULL,
                metadata TEXT
            )
            "#,
        )
        .execute(&pool)
        .await?;

        Ok(Self { pool })
    }

    pub async fn save_order(&self, order: &StoredOrder) -> Result<()> {
        sqlx::query(
            r#"
            INSERT INTO orders (id, symbol, side, order_type, qty, limit_price, created_at, status, alpaca_order_id)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)
            "#,
        )
        .bind(order.id.to_string())
        .bind(&order.symbol)
        .bind(&order.side)
        .bind(&order.order_type)
        .bind(order.qty)
        .bind(order.limit_price)
        .bind(order.created_at.to_rfc3339())
        .bind(&order.status)
        .bind(order.alpaca_order_id.as_ref())
        .execute(&self.pool)
        .await?;
        Ok(())
    }

    pub async fn save_signal(&self, signal: &StoredSignal) -> Result<()> {
        sqlx::query(
            r#"
            INSERT INTO signals (symbol, timestamp, signal_type, confidence, metadata)
            VALUES (?1, ?2, ?3, ?4, ?5)
            "#,
        )
        .bind(&signal.symbol)
        .bind(signal.timestamp.to_rfc3339())
        .bind(&signal.signal_type)
        .bind(signal.confidence)
        .bind(&signal.metadata)
        .execute(&self.pool)
        .await?;
        Ok(())
    }
}
