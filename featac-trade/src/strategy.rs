use crate::bar::Bar;
use crate::signal::{Signal, SignalType};
use crate::order::Order;
use anyhow::Result;

pub trait Strategy: Send + Sync {
    fn on_signal(&mut self, signal: &Signal, bar: &Bar) -> Result<Option<Order>>;
}

pub struct BuyAndHoldStrategy;

impl Strategy for BuyAndHoldStrategy {
    fn on_signal(&mut self, _signal: &Signal, bar: &Bar) -> Result<Option<Order>> {
        if bar.close > bar.open {
            Ok(Some(Order::market_buy(&bar.symbol, 1.0)))
        } else {
            Ok(None)
        }
    }
}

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
    fn on_signal(&mut self, signal: &Signal, _bar: &Bar) -> Result<Option<Order>> {
        match signal.signal_type {
            SignalType::Buy => {
                let qty = 1.0;
                *self.position_sizes.entry(signal.symbol.clone()).or_insert(0.0) += qty;
                Ok(Some(Order::market_buy(&signal.symbol, qty)))
            }
            SignalType::Sell => {
                let current = self.position_sizes.get(&signal.symbol).copied().unwrap_or(0.0);
                if current > 0.0 {
                    let qty = current.min(1.0);
                    if let Some(entry) = self.position_sizes.get_mut(&signal.symbol) {
                        *entry -= qty;
                    }
                    Ok(Some(Order::market_sell(&signal.symbol, qty)))
                } else {
                    Ok(None)
                }
            }
            SignalType::Hold => Ok(None),
        }
    }
}

pub struct TopKDropoffStrategy {
    #[allow(dead_code)]
    k: usize,
    holdings: std::collections::HashMap<String, f64>,
}

impl TopKDropoffStrategy {
    pub fn new(k: usize) -> Self {
        Self {
            k,
            holdings: std::collections::HashMap::new(),
        }
    }
}

impl Strategy for TopKDropoffStrategy {
    fn on_signal(&mut self, signal: &Signal, _bar: &Bar) -> Result<Option<Order>> {
        if signal.signal_type == SignalType::Sell {
            if let Some(holding) = self.holdings.get(&signal.symbol) {
                if *holding > 0.0 {
                    let qty = *holding;
                    self.holdings.insert(signal.symbol.clone(), 0.0);
                    return Ok(Some(Order::market_sell(&signal.symbol, qty)));
                }
            }
        }
        Ok(None)
    }
}
