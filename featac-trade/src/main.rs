mod bar;
mod config;
mod data;
mod execution;
mod features;
mod model;
mod order;
mod signal;
mod storage;
mod strategy;
mod utils;

use anyhow::Result;
use bar::{BarAggregator, BarSpecification};
use chrono::Utc;
use data::AlpacaDataClient;
use execution::AlpacaExecutionClient;
use features::FeatureEngine;
use model::{Model, RsiThresholdModel};
use std::collections::HashMap;
use std::time::Duration;
use storage::Storage;
use strategy::{BuyAndHoldStrategy, RsiThresholdStrategy, Strategy, TopKDropoffStrategy};
use tokio::time::interval;

#[tokio::main]
async fn main() -> Result<()> {
    utils::init_logging();

    let config = config::load("config/config.toml")?;
    tracing::info!("Loaded config: watchlist={:?}", config.trade.watchlist);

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

    const WS_PING_INTERVAL_SECS: u64 = 10;

    let mut ws_client =
        AlpacaDataClient::connect(&config.alpaca, &config.trade.watchlist, WS_PING_INTERVAL_SECS)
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
                        // Reset backoff on successful data
                        reconnect_backoff_secs = 2;
                        tracing::debug!("Trade: {} @ ${:.2}", trade.symbol, trade.price);
                        aggregator.on_trade(trade);
                    }
                    Ok(None) => {
                        tracing::warn!("WebSocket stream ended by server, reconnecting in {}s...", reconnect_backoff_secs);
                        tokio::time::sleep(Duration::from_secs(reconnect_backoff_secs)).await;
                        match AlpacaDataClient::connect(&config.alpaca, &config.trade.watchlist, WS_PING_INTERVAL_SECS).await {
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
                        match AlpacaDataClient::connect(&config.alpaca, &config.trade.watchlist, WS_PING_INTERVAL_SECS).await {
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
                    tracing::info!(
                        "Bar emitted: {} @ {} | O:{:.2} H:{:.2} L:{:.2} C:{:.2} V:{}",
                        bar.symbol, bar.timestamp, bar.open, bar.high, bar.low, bar.close, bar.volume
                    );

                    let engine = feature_engines
                        .entry(bar.symbol.clone())
                        .or_insert_with(FeatureEngine::new);

                    let features = engine.compute(&bar)?;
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
                        signal.signal_type, signal.symbol, signal.confidence
                    );

                    if let Some(mut order) = strategy.on_signal(&signal, &bar)? {
                        tracing::info!(
                            "Order created: {:?} {} {} @ market",
                            order.side, order.qty, order.symbol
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
                }
            }
        }
    }
}
