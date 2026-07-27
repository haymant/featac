use serde::Deserialize;
use anyhow::Result;
use std::fs;

#[derive(Debug, Clone, Deserialize)]
pub struct Config {
    pub alpaca: AlpacaConfig,
    pub trade: TradeConfig,
    pub storage: StorageConfig,
}

#[derive(Debug, Clone, Deserialize)]
pub struct AlpacaConfig {
    pub api_key: String,
    pub api_secret: String,
    pub base_url: String,
    pub websocket_url: String,
}

#[derive(Debug, Clone, Deserialize)]
pub struct TradeConfig {
    pub watchlist: Option<Vec<String>>,
    pub bar_interval_seconds: u64,
    pub strategy: String,
    pub rsi_buy_threshold: Option<f64>,
    pub rsi_sell_threshold: Option<f64>,
}

#[derive(Debug, Clone, Deserialize)]
pub struct StorageConfig {
    pub db_path: String,
}

pub fn load(path: &str) -> Result<Config> {
    let content = fs::read_to_string(path)?;
    let config: Config = toml::from_str(&content)?;
    Ok(config)
}
