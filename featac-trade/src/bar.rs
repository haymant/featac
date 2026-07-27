use chrono::{DateTime, Utc, TimeZone};
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Bar {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
    pub open: f64,
    pub high: f64,
    pub low: f64,
    pub close: f64,
    pub volume: u64,
}

#[derive(Debug, Clone)]
pub struct Trade {
    pub symbol: String,
    pub price: f64,
    pub size: u64,
    pub timestamp: DateTime<Utc>,
}

#[derive(Debug, Clone)]
pub struct BarSpecification {
    pub interval_seconds: i64,
}

impl BarSpecification {
    pub fn new(interval_seconds: u64) -> Self {
        Self {
            interval_seconds: interval_seconds as i64,
        }
    }
}

pub struct BarAggregator {
    spec: BarSpecification,
    current_bars: std::collections::HashMap<String, PartialBar>,
}

#[derive(Debug)]
struct PartialBar {
    #[allow(dead_code)]
    symbol: String,
    interval_start: DateTime<Utc>,
    open: f64,
    high: f64,
    low: f64,
    close: f64,
    volume: u64,
}

impl BarAggregator {
    pub fn new(spec: BarSpecification) -> Self {
        Self {
            spec,
            current_bars: std::collections::HashMap::new(),
        }
    }

    pub fn on_trade(&mut self, trade: Trade) {
        let interval_start = self.get_interval_start(trade.timestamp);
        let entry = self.current_bars.entry(trade.symbol.clone()).or_insert_with(|| PartialBar {
            symbol: trade.symbol.clone(),
            interval_start,
            open: trade.price,
            high: trade.price,
            low: trade.price,
            close: trade.price,
            volume: 0,
        });

        if entry.interval_start != interval_start {
            *entry = PartialBar {
                symbol: trade.symbol.clone(),
                interval_start,
                open: trade.price,
                high: trade.price,
                low: trade.price,
                close: trade.price,
                volume: trade.size,
            };
        } else {
            entry.high = entry.high.max(trade.price);
            entry.low = entry.low.min(trade.price);
            entry.close = trade.price;
            entry.volume += trade.size;
        }
    }

    pub fn try_emit_bar(&mut self, now: DateTime<Utc>) -> Vec<Bar> {
        let mut completed = Vec::new();
        let current_interval = self.get_interval_start(now);

        self.current_bars.retain(|symbol, partial| {
            if partial.interval_start < current_interval {
                completed.push(Bar {
                    symbol: symbol.clone(),
                    timestamp: partial.interval_start,
                    open: partial.open,
                    high: partial.high,
                    low: partial.low,
                    close: partial.close,
                    volume: partial.volume,
                });
                false
            } else {
                true
            }
        });

        completed
    }

    fn get_interval_start(&self, timestamp: DateTime<Utc>) -> DateTime<Utc> {
        let seconds = timestamp.timestamp();
        let interval_seconds = self.spec.interval_seconds;
        let start_seconds = (seconds / interval_seconds) * interval_seconds;
        Utc.timestamp_opt(start_seconds, 0).single().unwrap_or(timestamp)
    }
}
