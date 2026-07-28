use anyhow::Result;
use serde::Deserialize;
use std::fs;
use std::path::PathBuf;

// ── Top-level config ───────────────────────────────────────────────

#[derive(Debug, Clone, Deserialize)]
pub struct Config {
    pub alpaca: AlpacaConfig,
    pub trade: TradeConfig,
    pub storage: StorageConfig,
    #[serde(default)]
    pub featac: FeatacConfig,
}

// ── Alpaca connection ──────────────────────────────────────────────

#[derive(Debug, Clone, Deserialize)]
pub struct AlpacaConfig {
    pub api_key: String,
    pub api_secret: String,
    pub base_url: String,
    pub websocket_url: String,
}

// ── Trading parameters ─────────────────────────────────────────────

#[derive(Debug, Clone, Deserialize)]
pub struct TradeConfig {
    pub watchlist: Option<Vec<String>>,
    pub bar_interval_seconds: u64,
    pub strategy: String,
    /// When true, signals are logged but no orders are submitted.
    #[serde(default = "default_dry_run")]
    pub dry_run: bool,
    /// When true, process historical data + generate signals/orders at startup.
    /// When false, skip directly to WebSocket subscription.
    #[serde(default = "default_run_on_start")]
    pub run_on_start: bool,
    pub rsi_buy_threshold: Option<f64>,
    pub rsi_sell_threshold: Option<f64>,
}

fn default_dry_run() -> bool {
    true
}

fn default_run_on_start() -> bool {
    true
}

// ── SQLite storage (orders + signals only) ─────────────────────────

#[derive(Debug, Clone, Deserialize)]
pub struct StorageConfig {
    pub db_path: String,
}

// ── featac-feature CLI integration ─────────────────────────────────

#[derive(Debug, Clone, Default, Deserialize)]
pub struct FeatacConfig {
    /// Path to the featac C++ CLI binary (e.g. "./build/featac")
    #[serde(default = "default_featac_binary")]
    pub binary: String,
    /// Data directory containing DuckDB Parquet store (FEATAC_DATA_DIR).
    /// Falls back to env var FEATAC_DATA_DIR if empty.
    #[serde(default)]
    pub data_dir: String,
    /// Comma-separated list of indicators to compute.
    /// If empty or not specified, all TA-Lib indicators from DuckDB are used.
    #[serde(default)]
    pub indicators: Option<String>,
}

fn default_featac_binary() -> String {
    "./build/featac".to_string()
}

// ── Load ───────────────────────────────────────────────────────────

pub fn load(path: &str) -> Result<Config> {
    let content = fs::read_to_string(path)?;
    let mut config: Config = toml::from_str(&content)?;

    // Resolve FEATAC_DATA_DIR: config value takes precedence, fall back to env var
    if config.featac.data_dir.is_empty() {
        config.featac.data_dir = std::env::var("FEATAC_DATA_DIR").unwrap_or_default();
    }

    Ok(config)
}

impl FeatacConfig {
    /// Resolved data directory path, or None if not set.
    pub fn resolved_data_dir(&self) -> Option<PathBuf> {
        let dir = self.data_dir.trim();
        if dir.is_empty() {
            None
        } else {
            Some(PathBuf::from(dir))
        }
    }

    /// Return the list of configured indicator names.
    /// Returns an empty vec when unset, meaning "use all from DuckDB".
    pub fn indicator_list(&self) -> Vec<&str> {
        match &self.indicators {
            Some(s) if !s.trim().is_empty() => s
                .split(',')
                .map(|s| s.trim())
                .filter(|s| !s.is_empty())
                .collect(),
            _ => Vec::new(),
        }
    }

    /// Returns true when --indicators should be omitted (all TA-Lib).
    pub fn use_all_indicators(&self) -> bool {
        self.indicator_list().is_empty()
    }
}
