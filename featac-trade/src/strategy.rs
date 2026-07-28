use anyhow::Result;
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};

use std::collections::HashMap;

// ── Signal types ──────────────────────────────────────────────────

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum SignalType {
    Buy,
    Sell,
    Hold,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Signal {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
    pub signal_type: SignalType,
    pub confidence: f64,
    pub metadata: serde_json::Value,
}

/// A feature snapshot used for model evaluation.
///
/// All indicators come pre-computed from DuckDB / featac-feature.
/// The `indicators` map contains every TA-Lib indicator name->value
/// that the featac C++ service stored in the Parquet files (129+).
/// When no indicators are configured, **all** available ones are used.
#[derive(Debug, Clone)]
pub struct FeatureSnapshot {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
    pub close: f64,
    /// All pre-computed TA-Lib indicators: name → value
    pub indicators: HashMap<String, f64>,
}

// ── Pluggable model ────────────────────────────────────────────────

pub trait Model: Send {
    fn evaluate(&mut self, features: &FeatureSnapshot) -> Signal;
}

// ── RSI threshold model ────────────────────────────────────────────

pub struct RsiThresholdModel {
    buy_threshold: f64,
    sell_threshold: f64,
}

impl RsiThresholdModel {
    pub fn new(buy_threshold: f64, sell_threshold: f64) -> Self {
        Self {
            buy_threshold,
            sell_threshold,
        }
    }
}

impl Model for RsiThresholdModel {
    fn evaluate(&mut self, features: &FeatureSnapshot) -> Signal {
        let rsi_14 = features.indicators.get("RSI14").copied();
        let sma_20 = features.indicators.get("SMA20").copied();

        let signal_type = match rsi_14 {
            Some(rsi) if rsi < self.buy_threshold => SignalType::Buy,
            Some(rsi) if rsi > self.sell_threshold => SignalType::Sell,
            _ => SignalType::Hold,
        };

        let confidence = rsi_14.map_or(0.0, |rsi| {
            if rsi < self.buy_threshold {
                (self.buy_threshold - rsi) / self.buy_threshold
            } else if rsi > self.sell_threshold {
                (rsi - self.sell_threshold) / (100.0 - self.sell_threshold)
            } else {
                0.0
            }
        });

        Signal {
            symbol: features.symbol.clone(),
            timestamp: features.timestamp,
            signal_type,
            confidence,
            metadata: serde_json::json!({
                "rsi": rsi_14,
                "sma_20": sma_20,
            }),
        }
    }
}

// ── Strategy trait (decoupled order intent, not Nautilus-bound) ────

#[derive(Debug, Clone)]
pub struct OrderIntent {
    pub symbol: String,
    pub side: String, // "BUY" or "SELL"
    pub qty: f64,
}

pub trait Strategy: Send {
    fn on_signal(&mut self, signal: &Signal) -> Result<Option<OrderIntent>>;
}

// ── Buy & Hold ─────────────────────────────────────────────────────

pub struct BuyAndHoldStrategy;

impl Strategy for BuyAndHoldStrategy {
    fn on_signal(&mut self, signal: &Signal) -> Result<Option<OrderIntent>> {
        if signal.signal_type == SignalType::Buy {
            Ok(Some(OrderIntent {
                symbol: signal.symbol.clone(),
                side: "BUY".to_string(),
                qty: 1.0,
            }))
        } else {
            Ok(None)
        }
    }
}

// ── RSI Threshold ──────────────────────────────────────────────────

pub struct RsiThresholdStrategy {
    position_sizes: std::collections::HashMap<String, f64>,
}

impl RsiThresholdStrategy {
    pub fn new() -> Self {
        Self {
            position_sizes: std::collections::HashMap::new(),
        }
    }
}

impl Strategy for RsiThresholdStrategy {
    fn on_signal(&mut self, signal: &Signal) -> Result<Option<OrderIntent>> {
        match signal.signal_type {
            SignalType::Buy => {
                let entry = self.position_sizes.entry(signal.symbol.clone()).or_insert(0.0);
                *entry += 1.0;
                Ok(Some(OrderIntent {
                    symbol: signal.symbol.clone(),
                    side: "BUY".to_string(),
                    qty: 1.0,
                }))
            }
            SignalType::Sell => match self.position_sizes.get(&signal.symbol) {
                Some(&size) if size > 0.0 => {
                    let qty = size.min(1.0);
                    *self.position_sizes.get_mut(&signal.symbol).unwrap() -= qty;
                    Ok(Some(OrderIntent {
                        symbol: signal.symbol.clone(),
                        side: "SELL".to_string(),
                        qty,
                    }))
                }
                _ => Ok(None),
            },
            SignalType::Hold => Ok(None),
        }
    }
}

// ── Top-K Dropoff (stub) ───────────────────────────────────────────

#[allow(dead_code)]
pub struct TopKDropoffStrategy {
    k: usize,
    holdings: std::collections::HashMap<String, f64>,
}

#[allow(dead_code)]
impl TopKDropoffStrategy {
    pub fn new(k: usize) -> Self {
        Self {
            k,
            holdings: std::collections::HashMap::new(),
        }
    }
}

impl Strategy for TopKDropoffStrategy {
    fn on_signal(&mut self, signal: &Signal) -> Result<Option<OrderIntent>> {
        if signal.signal_type == SignalType::Sell {
            if let Some(&size) = self.holdings.get(&signal.symbol) {
                if size > 0.0 {
                    self.holdings.insert(signal.symbol.clone(), 0.0);
                    return Ok(Some(OrderIntent {
                        symbol: signal.symbol.clone(),
                        side: "SELL".to_string(),
                        qty: size,
                    }));
                }
            }
        }
        Ok(None)
    }
}
