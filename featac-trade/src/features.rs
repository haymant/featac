use crate::bar::Bar;
use anyhow::Result;
use serde::{Deserialize, Serialize};
use ta::indicators::{RelativeStrengthIndex, SimpleMovingAverage};
use ta::Next;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Features {
    pub symbol: String,
    pub timestamp: chrono::DateTime<chrono::Utc>,
    pub open: f64,
    pub high: f64,
    pub low: f64,
    pub close: f64,
    pub volume: u64,
    pub rsi_14: Option<f64>,
    pub sma_20: Option<f64>,
    pub macd_line: Option<f64>,
    pub returns_1d: Option<f64>,
    pub volatility_20d: Option<f64>,
}

pub struct FeatureEngine {
    price_history: Vec<f64>,
    rsi: RelativeStrengthIndex,
    sma: SimpleMovingAverage,
}

impl FeatureEngine {
    pub fn new() -> Self {
        Self {
            price_history: Vec::new(),
            rsi: RelativeStrengthIndex::new(14).expect("Valid RSI period"),
            sma: SimpleMovingAverage::new(20).expect("Valid SMA period"),
        }
    }

    pub fn compute(&mut self, bar: &Bar) -> Result<Features> {
        let close = bar.close;

        self.price_history.push(close);

        let rsi_val = self.rsi.next(close);
        let sma_val = self.sma.next(close);

        let returns_1d = if self.price_history.len() >= 2 {
            let prev = self.price_history[self.price_history.len() - 2];
            Some((close - prev) / prev)
        } else {
            None
        };

        let volatility_20d = if self.price_history.len() >= 20 {
            let recent: Vec<f64> = self.price_history.iter().rev().take(20).cloned().collect();
            let mean = recent.iter().sum::<f64>() / recent.len() as f64;
            let variance = recent.iter().map(|p| (p - mean).powi(2)).sum::<f64>() / recent.len() as f64;
            Some(variance.sqrt())
        } else {
            None
        };

        Ok(Features {
            symbol: bar.symbol.clone(),
            timestamp: bar.timestamp,
            open: bar.open,
            high: bar.high,
            low: bar.low,
            close: bar.close,
            volume: bar.volume,
            rsi_14: Some(rsi_val),
            sma_20: Some(sma_val),
            macd_line: None,
            returns_1d,
            volatility_20d,
        })
    }
}
