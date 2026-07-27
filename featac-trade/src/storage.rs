use crate::order::Order;
use crate::signal::Signal;
use crate::features::Features;
use anyhow::Result;
use sqlx::{SqlitePool, sqlite::SqliteConnectOptions};
use std::str::FromStr;

pub struct Storage {
    pool: SqlitePool,
}

impl Storage {
    pub async fn new(db_path: &str) -> Result<Self> {
        let options = SqliteConnectOptions::from_str(&format!("sqlite://{}", db_path))?
            .create_if_missing(true);

        let pool = SqlitePool::connect_with(options).await?;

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
            "#
        ).execute(&pool).await?;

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
            "#
        ).execute(&pool).await?;

        sqlx::query(
            r#"
            CREATE TABLE IF NOT EXISTS features (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                symbol TEXT NOT NULL,
                timestamp TEXT NOT NULL,
                open REAL NOT NULL,
                high REAL NOT NULL,
                low REAL NOT NULL,
                close REAL NOT NULL,
                volume INTEGER NOT NULL,
                rsi_14 REAL,
                sma_20 REAL,
                macd_line REAL,
                returns_1d REAL,
                volatility_20d REAL
            )
            "#
        ).execute(&pool).await?;

        Ok(Self { pool })
    }

    pub async fn save_order(&self, order: &Order) -> Result<()> {
        sqlx::query(
            r#"
            INSERT INTO orders (id, symbol, side, order_type, qty, limit_price, created_at, status, alpaca_order_id)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)
            "#
        )
        .bind(order.id.to_string())
        .bind(&order.symbol)
        .bind(format!("{:?}", order.side))
        .bind(format!("{:?}", order.order_type))
        .bind(order.qty)
        .bind(order.limit_price)
        .bind(order.created_at.to_rfc3339())
        .bind(format!("{:?}", order.status))
        .bind(order.alpaca_order_id.as_ref())
        .execute(&self.pool).await?;

        Ok(())
    }

    pub async fn save_signal(&self, signal: &Signal) -> Result<()> {
        sqlx::query(
            r#"
            INSERT INTO signals (symbol, timestamp, signal_type, confidence, metadata)
            VALUES (?1, ?2, ?3, ?4, ?5)
            "#
        )
        .bind(&signal.symbol)
        .bind(signal.timestamp.to_rfc3339())
        .bind(format!("{:?}", signal.signal_type))
        .bind(signal.confidence)
        .bind(signal.metadata.to_string())
        .execute(&self.pool).await?;

        Ok(())
    }

    pub async fn save_features(&self, features: &Features) -> Result<()> {
        sqlx::query(
            r#"
            INSERT INTO features 
            (symbol, timestamp, open, high, low, close, volume, rsi_14, sma_20, macd_line, returns_1d, volatility_20d)
            VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12)
            "#
        )
        .bind(&features.symbol)
        .bind(features.timestamp.to_rfc3339())
        .bind(features.open)
        .bind(features.high)
        .bind(features.low)
        .bind(features.close)
        .bind(features.volume as i64)
        .bind(features.rsi_14)
        .bind(features.sma_20)
        .bind(features.macd_line)
        .bind(features.returns_1d)
        .bind(features.volatility_20d)
        .execute(&self.pool).await?;

        Ok(())
    }
}
