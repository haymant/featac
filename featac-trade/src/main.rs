mod bar;
mod config;
mod data;
mod duckdb_source;
mod execution;
mod features;
mod model;
mod order;
mod signal;
mod storage;
mod strategy;
mod utils;

use anyhow::Result;
use bar::{Bar, BarAggregator, BarSpecification};
use chrono::Utc;
use data::AlpacaDataClient;
use duckdb_source::DuckDbSource;
use execution::AlpacaExecutionClient;
use features::FeatureEngine;
use model::{Model, RsiThresholdModel};
use std::collections::HashMap;
use std::time::Duration;
use storage::Storage;
use strategy::{BuyAndHoldStrategy, RsiThresholdStrategy, Strategy, TopKDropoffStrategy};
use tokio::time::interval;

/// Process a single completed bar through the full pipeline:
/// feature computation → persist → model evaluation → signal → order.
async fn process_bar(
    bar: &Bar,
    feature_engines: &mut HashMap<String, FeatureEngine>,
    model: &mut dyn Model,
    strategy: &mut dyn Strategy,
    storage: &Storage,
    execution_client: &AlpacaExecutionClient,
) -> Result<()> {
    tracing::info!(
        "Bar emitted: {} @ {} | O:{:.2} H:{:.2} L:{:.2} C:{:.2} V:{}",
        bar.symbol,
        bar.timestamp,
        bar.open,
        bar.high,
        bar.low,
        bar.close,
        bar.volume
    );

    let engine = feature_engines
        .entry(bar.symbol.clone())
        .or_insert_with(FeatureEngine::new);

    let features = engine.compute(bar)?;
    if let Err(e) = storage.save_features(&features).await {
        tracing::error!("Failed to save features: {}", e);
    }
    tracing::info!(
        "Features computed for {}: RSI={:.2}, SMA={:.2}",
        features.symbol,
        features.rsi_14.unwrap_or(0.0),
        features.sma_20.unwrap_or(0.0)
    );

    let signal = model.evaluate(&features);
    if let Err(e) = storage.save_signal(&signal).await {
        tracing::error!("Failed to save signal: {}", e);
    }
    tracing::info!(
        "Signal generated: {:?} for {} (confidence: {:.2})",
        signal.signal_type,
        signal.symbol,
        signal.confidence
    );

    if let Some(mut order) = strategy.on_signal(&signal, bar)? {
        tracing::info!(
            "Order created: {:?} {} {} @ market",
            order.side,
            order.qty,
            order.symbol
        );

        match execution_client.submit_order(&mut order).await {
            Ok(()) => {
                tracing::info!("Order submitted successfully: {}", order.id);
                if let Err(e) = storage.save_order(&order).await {
                    tracing::error!("Failed to save order: {}", e);
                }
            }
            Err(e) => {
                tracing::error!("Order submission failed: {}", e);
                if let Err(e) = storage.save_order(&order).await {
                    tracing::error!("Failed to save rejected order: {}", e);
                }
            }
        }
    }

    Ok(())
}

#[tokio::main]
async fn main() -> Result<()> {
    utils::init_logging();

    let config = config::load("config/config.toml")?;
    tracing::info!("Loaded config");

    let storage = Storage::new(&config.storage.db_path).await?;
    tracing::info!("Storage initialized at {}", config.storage.db_path);

    let execution_client = AlpacaExecutionClient::new(config.alpaca.clone());

    let bar_spec = BarSpecification::new(config.trade.bar_interval_seconds);
    let mut aggregator = BarAggregator::new(bar_spec);

    let mut feature_engines: HashMap<String, FeatureEngine> = HashMap::new();

    let buy_threshold = config.trade.rsi_buy_threshold.unwrap_or(30.0);
    let sell_threshold = config.trade.rsi_sell_threshold.unwrap_or(70.0);
    let mut model = RsiThresholdModel::new(buy_threshold, sell_threshold);

    let mut strategy: Box<dyn Strategy> = match config.trade.strategy.as_str() {
        "buy_and_hold" => Box::new(BuyAndHoldStrategy),
        "rsi_threshold" => Box::new(RsiThresholdStrategy::new()),
        "top_k_dropoff" => Box::new(TopKDropoffStrategy::new(3)),
        _ => Box::new(RsiThresholdStrategy::new()),
    };

    // ── Resolve watchlist ────────────────────────────────────────────
    let watchlist: Vec<String> = match &config.trade.watchlist {
        Some(symbols) if !symbols.is_empty() => symbols.clone(),
        _ => {
            tracing::info!("No watchlist in config — attempting to load from DuckDB symbols table");
            match DuckDbSource::new()? {
                Some(src) => {
                    let symbols = src.get_symbols()?;
                    if symbols.is_empty() {
                        anyhow::bail!(
                            "No symbols found in DuckDB. Either set trade.watchlist in config.toml, \
                             or set FEATAC_DATA_DIR to a directory with pre-computed indicator data."
                        );
                    }
                    tracing::info!("Loaded {} symbols from DuckDB: {:?}", symbols.len(), symbols);
                    symbols
                }
                None => {
                    anyhow::bail!(
                        "No watchlist configured and FEATAC_DATA_DIR is not set. \
                         Please set trade.watchlist in config.toml or export FEATAC_DATA_DIR."
                    );
                }
            }
        }
    };
    tracing::info!("Watchlist resolved: {:?}", watchlist);

    // ── Historical backfill ──────────────────────────────────────────
    // Load pre-computed TA-Lib features from DuckDB Parquet and run
    // them through the model/strategy pipeline.  No need to replay raw
    // OHLCV through FeatureEngine — the featac C++ service already
    // computed and cached all indicators (RSI, SMA, MACD, …).
    if let Ok(Some(duckdb)) = DuckDbSource::new() {
        tracing::info!("Starting historical backfill from DuckDB Parquet store");

        for symbol in &watchlist {
            match duckdb.get_historical_features(symbol) {
                Ok(feature_rows) => {
                    tracing::info!(
                        "Loaded {} pre-computed feature rows for {}",
                        feature_rows.len(),
                        symbol
                    );

                    // Convert each row into a Features struct and persist.
                    // We use prev_close to compute 1-day returns.
                    let mut prev_close: Option<f64> = None;
                    let mut last_features: Option<features::Features> = None;

                    for row in &feature_rows {
                        let f = row.to_features(symbol, prev_close);
                        prev_close = Some(row.close);

                        if let Err(e) = storage.save_features(&f).await {
                            tracing::error!("Failed to save backfill features: {}", e);
                        }
                        last_features = Some(f);
                    }

                    // Evaluate the *last* row to generate a signal
                    // and potentially submit an order.
                    if let Some(features) = &last_features {
                        let signal = model.evaluate(features);
                        if let Err(e) = storage.save_signal(&signal).await {
                            tracing::error!("Failed to save backfill signal: {}", e);
                        }
                        tracing::info!(
                            "Historical signal for {}: {:?} (confidence: {:.2}) based on \
                             pre-computed RSI={:.1}, SMA={:.1}",
                            symbol,
                            signal.signal_type,
                            signal.confidence,
                            features.rsi_14.unwrap_or(0.0),
                            features.sma_20.unwrap_or(0.0)
                        );

                        // Build a synthetic Bar from the last row so
                        // the strategy can inspect it.
                        let last_row = &feature_rows[feature_rows.len() - 1];
                        let last_bar = Bar {
                            symbol: symbol.clone(),
                            timestamp: last_row.timestamp,
                            open: last_row.open,
                            high: last_row.high,
                            low: last_row.low,
                            close: last_row.close,
                            volume: last_row.volume,
                        };

                        if let Some(mut order) = strategy.on_signal(&signal, &last_bar)? {
                            tracing::info!(
                                "Historical order: {:?} {} {} @ market",
                                order.side,
                                order.qty,
                                order.symbol
                            );
                            match execution_client.submit_order(&mut order).await {
                                Ok(()) => {
                                    tracing::info!(
                                        "Historical order submitted: {}",
                                        order.id
                                    );
                                    if let Err(e) = storage.save_order(&order).await {
                                        tracing::error!("Failed to save order: {}", e);
                                    }
                                }
                                Err(e) => {
                                    tracing::error!(
                                        "Historical order submission failed: {}",
                                        e
                                    );
                                }
                            }
                        }
                    }
                }
                Err(e) => {
                    tracing::warn!("Skipping historical backfill for {}: {}", symbol, e);
                }
            }
        }
        tracing::info!("Historical backfill complete");
    } else {
        tracing::info!(
            "FEATAC_DATA_DIR not available — skipping historical backfill"
        );
    }

    // ── Real-time WebSocket loop ─────────────────────────────────────
    const WS_PING_INTERVAL_SECS: u64 = 10;

    let mut ws_client = AlpacaDataClient::connect(&config.alpaca, &watchlist, WS_PING_INTERVAL_SECS)
        .await?;
    tracing::info!("Connected to Alpaca WebSocket data stream");

    let mut bar_emit_interval = interval(Duration::from_secs(config.trade.bar_interval_seconds));
    let mut reconnect_backoff_secs: u64 = 2;
    const MAX_BACKOFF_SECS: u64 = 60;

    loop {
        tokio::select! {
            trade_result = ws_client.next_trade() => {
                match trade_result {
                    Ok(Some(trade)) => {
                        reconnect_backoff_secs = 2;
                        tracing::debug!("Trade: {} @ ${:.2}", trade.symbol, trade.price);
                        aggregator.on_trade(trade);
                    }
                    Ok(None) => {
                        tracing::warn!("WebSocket stream ended, reconnecting in {}s...", reconnect_backoff_secs);
                        tokio::time::sleep(Duration::from_secs(reconnect_backoff_secs)).await;
                        match AlpacaDataClient::connect(&config.alpaca, &watchlist, WS_PING_INTERVAL_SECS).await {
                            Ok(new_client) => {
                                ws_client = new_client;
                                reconnect_backoff_secs = 2;
                                tracing::info!("Reconnected to Alpaca WebSocket");
                            }
                            Err(e) => {
                                tracing::error!("Reconnection failed: {}", e);
                                reconnect_backoff_secs = (reconnect_backoff_secs * 2).min(MAX_BACKOFF_SECS);
                            }
                        }
                    }
                    Err(e) => {
                        tracing::error!("WebSocket error: {}, reconnecting in {}s...", e, reconnect_backoff_secs);
                        tokio::time::sleep(Duration::from_secs(reconnect_backoff_secs)).await;
                        match AlpacaDataClient::connect(&config.alpaca, &watchlist, WS_PING_INTERVAL_SECS).await {
                            Ok(new_client) => {
                                ws_client = new_client;
                                reconnect_backoff_secs = 2;
                                tracing::info!("Reconnected to Alpaca WebSocket");
                            }
                            Err(e) => {
                                tracing::error!("Reconnection failed: {}", e);
                                reconnect_backoff_secs = (reconnect_backoff_secs * 2).min(MAX_BACKOFF_SECS);
                            }
                        }
                    }
                }
            }

            _ = bar_emit_interval.tick() => {
                let now = Utc::now();
                let bars = aggregator.try_emit_bar(now);

                for bar in bars {
                    if let Err(e) = process_bar(
                        &bar,
                        &mut feature_engines,
                        &mut model,
                        &mut *strategy,
                        &storage,
                        &execution_client,
                    ).await {
                        tracing::error!("Error processing bar: {}", e);
                    }
                }
            }
        }
    }
}
