use crate::features::Features;
use crate::signal::{Signal, SignalType};

pub trait Model {
    fn evaluate(&mut self, features: &Features) -> Signal;
}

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
    fn evaluate(&mut self, features: &Features) -> Signal {
        let signal_type = if let Some(rsi) = features.rsi_14 {
            if rsi < self.buy_threshold {
                SignalType::Buy
            } else if rsi > self.sell_threshold {
                SignalType::Sell
            } else {
                SignalType::Hold
            }
        } else {
            SignalType::Hold
        };

        let confidence = features.rsi_14.map(|rsi| {
            if rsi < self.buy_threshold {
                1.0 - (rsi / self.buy_threshold)
            } else if rsi > self.sell_threshold {
                (rsi - self.sell_threshold) / (100.0 - self.sell_threshold)
            } else {
                0.0
            }
        }).unwrap_or(0.0);

        Signal {
            symbol: features.symbol.clone(),
            timestamp: features.timestamp,
            signal_type,
            confidence,
            metadata: serde_json::json!({
                "rsi": features.rsi_14,
                "sma_20": features.sma_20,
            }),
        }
    }
}
