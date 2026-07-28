// Allow dead code — many components are forward-looking APIs
// kept for future extensibility (featac CLI wrapper, indicator
// discovery, order status tracking, etc.).
#![allow(dead_code)]

mod config;
mod data;
mod duckdb_source;
mod execution;
mod featac_client;
mod storage;
mod strategy;
mod utils;

use anyhow::Result;
use chrono::Utc;
use data::AlpacaDataClient;
use duckdb_source::{DuckDbSource, append_bar_to_parquet};
use execution::AlpacaExecutionClient;
use std::collections::HashMap;
use std::path::PathBuf;
use std::time::Duration;
use storage::{StoredOrder, StoredSignal, Storage};
use strategy::{
    BuyAndHoldStrategy, FeatureSnapshot, Model, RsiThresholdModel,
    RsiThresholdStrategy, Strategy, TopKDropoffStrategy,
};
use tokio::time::interval;

// ── Trade & Bar types (simple local structs) ──────────────────────

#[derive(Debug, Clone)]
struct Trade {
    symbol: String,
    price: f64,
    size: u64,
    timestamp: chrono::DateTime<Utc>,
}

#[derive(Debug, Clone)]
struct Bar {
    symbol: String,
    timestamp: chrono::DateTime<Utc>,
    open: f64,
    high: f64,
    low: f64,
    close: f64,
    volume: u64,
}

// ── Bar aggregator ─────────────────────────────────────────────────

struct BarSpec {
    interval_seconds: u64,
}

impl BarSpec {
    fn new(secs: u64) -> Self {
        Self {
            interval_seconds: secs,
        }
    }

    fn floor(&self, ts: &chrono::DateTime<Utc>) -> chrono::DateTime<Utc> {
        let secs = ts.timestamp() / self.interval_seconds as i64 * self.interval_seconds as i64;
        chrono::DateTime::from_timestamp(secs, 0).unwrap()
    }
}

#[derive(Clone)]
struct BarAccum {
    interval_start: chrono::DateTime<Utc>,
    open: f64,
    high: f64,
    low: f64,
    close: f64,
    volume: u64,
}

struct BarAggregator {
    spec: BarSpec,
    buckets: HashMap<String, BarAccum>,
}

impl BarAggregator {
    fn new(spec: BarSpec) -> Self {
        Self {
            spec,
            buckets: HashMap::new(),
        }
    }

    fn on_trade(&mut self, trade: &Trade) {
        let start = self.spec.floor(&trade.timestamp);
        let b = self.buckets.entry(trade.symbol.clone()).or_insert(BarAccum {
            interval_start: start,
            open: trade.price,
            high: trade.price,
            low: trade.price,
            close: trade.price,
            volume: 0,
        });
        b.high = b.high.max(trade.price);
        b.low = b.low.min(trade.price);
        b.close = trade.price;
        b.volume += trade.size;
    }

    /// Emit and remove all completed buckets (those whose interval has passed).
    fn try_emit_bar(&mut self, now: chrono::DateTime<Utc>) -> Vec<Bar> {
        let current_start = self.spec.floor(&now);
        let mut out = Vec::new();
        self.buckets.retain(|symbol, accum| {
            if accum.interval_start < current_start {
                out.push(Bar {
                    symbol: symbol.clone(),
                    timestamp: accum.interval_start,
                    open: accum.open,
                    high: accum.high,
                    low: accum.low,
                    close: accum.close,
                    volume: accum.volume,
                });
                false // remove
            } else {
                true // keep
            }
        });
        out
    }
}

#[tokio::main]
async fn main() -> Result<()> {
    utils::init_logging();

    let config = config::load("config/config.toml")?;
    tracing::info!("Loaded config");

    let storage = Storage::new(&config.storage.db_path).await?;
    tracing::info!("Storage initialized at {}", config.storage.db_path);

    let execution_client = AlpacaExecutionClient::new(config.alpaca.clone());

    let featac = featac_client::FeatacClient::new(config.featac.clone());
    if !featac.is_available() {
        tracing::warn!("featac binary not found at '{}'", config.featac.binary);
    } else {
        tracing::info!("featac client ready at '{}'", config.featac.binary);
    }

    let buy_threshold = config.trade.rsi_buy_threshold.unwrap_or(30.0);
    let sell_threshold = config.trade.rsi_sell_threshold.unwrap_or(70.0);
    let mut model: Box<dyn Model> = Box::new(RsiThresholdModel::new(buy_threshold, sell_threshold));
    let mut strategy: Box<dyn Strategy> = match config.trade.strategy.as_str() {
        "buy_and_hold" => Box::new(BuyAndHoldStrategy),
        "rsi_threshold" => Box::new(RsiThresholdStrategy::new()),
        "top_k_dropoff" => Box::new(TopKDropoffStrategy::new(3)),
        _ => Box::new(RsiThresholdStrategy::new()),
    };

    // ── Resolve watchlist ──────────────────────────────────────────
    let watchlist: Vec<String> = match &config.trade.watchlist {
        Some(symbols) if !symbols.is_empty() => symbols.clone(),
        _ => {
            tracing::info!("No watchlist in config — loading from DuckDB symbols table");
            match DuckDbSource::new()? {
                Some(src) => {
                    let symbols = src.get_symbols()?;
                    if symbols.is_empty() {
                        anyhow::bail!("No symbols in DuckDB. Set trade.watchlist or export FEATAC_DATA_DIR.");
                    }
                    tracing::info!("Loaded {} symbols from DuckDB: {:?}", symbols.len(), symbols);
                    symbols
                }
                None => anyhow::bail!("No watchlist and FEATAC_DATA_DIR not set."),
            }
        }
    };
    tracing::info!("Watchlist resolved: {:?}", watchlist);

    // ── Historical backfill from DuckDB ────────────────────────────
    if config.trade.run_on_start {
        if let Ok(Some(duckdb)) = DuckDbSource::new() {
            tracing::info!("Starting historical backfill from DuckDB Parquet store");
            for symbol in &watchlist {
                let feature_rows = match duckdb.get_historical_features(symbol) {
                    Ok(rows) => rows,
                    Err(e) => {
                        tracing::warn!("Skipping {}: {}", symbol, e);
                        continue;
                    }
                };
                tracing::info!("Loaded {} pre-computed feature rows for {}", feature_rows.len(), symbol);

                // Take last row, build FeatureSnapshot with ALL pre-computed indicators
                let last = match feature_rows.last() {
                    Some(r) => r,
                    None => continue,
                };
                let features = FeatureSnapshot {
                    symbol: symbol.clone(),
                    timestamp: last.timestamp,
                    close: last.close,
                    indicators: last.indicators.clone(),
                };

                let signal = model.evaluate(&features);
                let stored_signal = StoredSignal {
                    symbol: signal.symbol.clone(),
                    timestamp: signal.timestamp,
                    signal_type: format!("{:?}", signal.signal_type),
                    confidence: signal.confidence,
                    metadata: signal.metadata.to_string(),
                };
                let _ = storage.save_signal(&stored_signal).await;

                let dry_run = config.trade.dry_run;

                tracing::info!(
                    "Historical signal for {}: {:?} (confidence: {:.2}, indicators: {} total){}",
                    symbol, signal.signal_type, signal.confidence,
                    features.indicators.len(),
                    if dry_run { " [dry-run]" } else { "" },
                );

                if !dry_run {
                    if let Ok(Some(intent)) = strategy.on_signal(&signal) {
                        let mut order = execution::Order::market(&intent.symbol, &intent.side, intent.qty);
                        tracing::info!("Historical order: {:?} {} {}", intent.side, intent.qty, intent.symbol);
                        match execution_client.submit_order(&mut order).await {
                            Ok(()) => {
                                tracing::info!("Historical order submitted: {}", order.id);
                                let _ = storage.save_order(&StoredOrder::from(&order)).await;
                            }
                            Err(e) => tracing::error!("Historical order failed: {}", e),
                        }
                    }
                } else if let Ok(Some(intent)) = strategy.on_signal(&signal) {
                    tracing::info!(
                        "[dry-run] Would place historical order: {:?} {} {}",
                        intent.side, intent.qty, intent.symbol,
                    );
                }
            }
            tracing::info!("Historical backfill complete");
        } else {
            tracing::info!("FEATAC_DATA_DIR not available — skipping historical backfill");
        }
    } else {
        tracing::info!("run_on_start=false — skipping historical backfill");
    }

    // ── Real-time WebSocket loop ──────────────────────────────────
    const WS_PING_INTERVAL_SECS: u64 = 10;

    let mut ws_client = AlpacaDataClient::connect(&config.alpaca, &watchlist, WS_PING_INTERVAL_SECS)
        .await?;
    tracing::info!("Connected to Alpaca WebSocket data stream");

    let mut aggregator = BarAggregator::new(BarSpec::new(config.trade.bar_interval_seconds));
    let mut bar_emit_interval = interval(Duration::from_secs(config.trade.bar_interval_seconds));
    let mut reconnect_backoff_secs: u64 = 2;
    const MAX_BACKOFF_SECS: u64 = 60;

    loop {
        tokio::select! {
            trade_result = ws_client.next_trade() => {
                match trade_result {
                    Ok(Some(trade)) => {
                        reconnect_backoff_secs = 2;
                        aggregator.on_trade(&Trade {
                            symbol: trade.symbol,
                            price: trade.price,
                            size: trade.size,
                            timestamp: trade.timestamp,
                        });
                    }
                    Ok(None) => {
                        tracing::warn!("WebSocket ended, reconnecting in {}s...", reconnect_backoff_secs);
                        tokio::time::sleep(Duration::from_secs(reconnect_backoff_secs)).await;
                        reconnect_backoff_secs = (reconnect_backoff_secs * 2).min(MAX_BACKOFF_SECS);
                        if let Ok(client) = AlpacaDataClient::connect(&config.alpaca, &watchlist, WS_PING_INTERVAL_SECS).await {
                            ws_client = client;
                            reconnect_backoff_secs = 2;
                            tracing::info!("Reconnected");
                        }
                    }
                    Err(e) => {
                        tracing::error!("WS error: {}", e);
                    }
                }
            }
            _ = bar_emit_interval.tick() => {
                let now = Utc::now();
                for bar in aggregator.try_emit_bar(now) {
                    let date_key = bar.timestamp.format("%Y-%m-%d");

                    // ── Step 1: Bar constructed ─────────────────────
                    tracing::info!(
                        "Bar constructed: {} {} | O={:.2} H={:.2} L={:.2} C={:.2} V={}",
                        bar.symbol, date_key, bar.open, bar.high, bar.low, bar.close, bar.volume,
                    );

                    // ── Step 2: Persist bar to DuckDB Parquet ────────
                    let data_dir = PathBuf::from(&config.featac.data_dir);
                    if data_dir.is_dir() {
                        // Convert to the shared Bar type from duckdb_source
                        let db_bar = duckdb_source::Bar {
                            symbol: bar.symbol.clone(),
                            timestamp: bar.timestamp,
                            open: bar.open,
                            high: bar.high,
                            low: bar.low,
                            close: bar.close,
                            volume: bar.volume,
                        };
                        if let Err(e) = append_bar_to_parquet(&db_bar, &data_dir) {
                            tracing::error!(
                                "Failed to persist bar for {}: {}",
                                bar.symbol, e,
                            );
                        } else {
                            tracing::info!(
                                "DuckDB bar persisted for {} (date: {})",
                                bar.symbol, date_key,
                            );
                        }

                        // ── Step 3: Recompute indicators via featac ──
                        if featac.is_available() {
                            let indicator_config = if config.featac.use_all_indicators() {
                                "all TA-Lib".to_string()
                            } else {
                                config.featac.indicators.as_deref().unwrap_or("all TA-Lib").to_string()
                            };
                            tracing::info!(
                                "featac indicators re-triggered for {} [{}]",
                                bar.symbol, indicator_config,
                            );

                            // Compute from a wide enough window for indicator warmup
                            let from_date = "2000-01-01";
                            let to_date = &date_key.to_string();
                            if let Err(e) = featac.compute_indicators(
                                &[bar.symbol.clone()],
                                from_date,
                                to_date,
                            ) {
                                tracing::error!(
                                    "featac indicators failed for {}: {}",
                                    bar.symbol, e,
                                );
                            } else {
                                tracing::info!(
                                    "featac indicators computed successfully for {}",
                                    bar.symbol,
                                );
                            }
                        } else {
                            tracing::warn!(
                                "featac binary not available — indicators not recomputed for {}",
                                bar.symbol,
                            );
                        }

                        // ── Step 4: Feature snapshot from DuckDB ────
                        let indicators = DuckDbSource::new()
                            .ok()
                            .flatten()
                            .and_then(|duckdb| {
                                duckdb
                                    .get_historical_features(&bar.symbol)
                                    .ok()
                                    .and_then(|rows| rows.last().cloned())
                                    .map(|row| row.indicators)
                            })
                            .unwrap_or_default();

                        let snapshot = FeatureSnapshot {
                            symbol: bar.symbol.clone(),
                            timestamp: bar.timestamp,
                            close: bar.close,
                            indicators,
                        };

                        tracing::info!(
                            "Indicators loaded: {} indicators for {} (RSI14={:.1}, SMA20={:.1})",
                            snapshot.indicators.len(),
                            bar.symbol,
                            snapshot.indicators.get("RSI14").copied().unwrap_or(f64::NAN),
                            snapshot.indicators.get("SMA20").copied().unwrap_or(f64::NAN),
                        );

                        let signal = model.evaluate(&snapshot);
                        let stored_signal = StoredSignal {
                            symbol: signal.symbol.clone(),
                            timestamp: signal.timestamp,
                            signal_type: format!("{:?}", signal.signal_type),
                            confidence: signal.confidence,
                            metadata: signal.metadata.to_string(),
                        };
                        let _ = storage.save_signal(&stored_signal).await;

                        let dry_run = config.trade.dry_run;

                        tracing::info!(
                            "Signal: {:?} {} (conf: {:.2}){}",
                            signal.signal_type, signal.symbol, signal.confidence,
                            if dry_run { " [dry-run — no order placed]" } else { "" },
                        );

                        if !dry_run {
                            if let Ok(Some(intent)) = strategy.on_signal(&signal) {
                                let mut order = execution::Order::market(&intent.symbol, &intent.side, intent.qty);
                                tracing::info!("Order: {:?} {} {}", intent.side, intent.qty, intent.symbol);
                                match execution_client.submit_order(&mut order).await {
                                    Ok(()) => {
                                        tracing::info!("Order submitted: {}", order.id);
                                        let _ = storage.save_order(&StoredOrder::from(&order)).await;
                                    }
                                    Err(e) => tracing::error!("Order failed: {}", e),
                                }
                            }
                        } else if let Ok(Some(intent)) = strategy.on_signal(&signal) {
                            tracing::info!(
                                "[dry-run] Would place order: {:?} {} {}",
                                intent.side, intent.qty, intent.symbol,
                            );
                        }
                    } else {
                        tracing::warn!(
                            "Cannot process bar for {}: FEATAC_DATA_DIR not available",
                            bar.symbol,
                        );
                    }
                }
            }
        }
    }
}
