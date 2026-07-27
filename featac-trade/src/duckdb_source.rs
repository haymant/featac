use std::collections::HashMap;
use std::env;
use std::path::PathBuf;

use anyhow::{Result, anyhow};
use chrono::{DateTime, NaiveDateTime, TimeZone, Utc};
use duckdb::Connection;

use crate::bar::Bar;
use crate::features::Features;

/// A single timestamp with all pre-computed TA-Lib indicators (pivoted
/// from the normalised `(timestamp, indicator_name, value)` layout in
/// the Parquet store) plus OHLCV values.
#[derive(Debug, Clone)]
pub struct HistoricalFeaturesRow {
    pub timestamp: DateTime<Utc>,
    pub open: f64,
    pub high: f64,
    pub low: f64,
    pub close: f64,
    pub volume: u64,
    /// Map of indicator name → value (e.g. `"RSI14" → 45.2`).
    pub indicators: HashMap<String, f64>,
}

impl HistoricalFeaturesRow {
    /// Convert this row into a `Features` struct by mapping known
    /// TA-Lib indicator names to the corresponding fields.
    pub fn to_features(&self, symbol: &str, prev_close: Option<f64>) -> Features {
        Features {
            symbol: symbol.to_string(),
            timestamp: self.timestamp,
            open: self.open,
            high: self.high,
            low: self.low,
            close: self.close,
            volume: self.volume,
            rsi_14: self.indicators.get("RSI14").copied(),
            sma_20: self.indicators.get("SMA20").copied(),
            macd_line: self.indicators.get("MACD_LINE").copied(),
            returns_1d: prev_close
                .map(|prev| (self.close - prev) / prev),
            volatility_20d: None, // computed from close series, not from single row
        }
    }
}

/// Reads historical OHLCV data and **pre-computed TA-Lib indicators**
/// from DuckDB Parquet files produced by the featac C++ service.
///
/// Expects `FEATAC_DATA_DIR` to point to the same directory used when
/// running `./build/featac indicators ...`.
pub struct DuckDbSource {
    conn: Connection,
    data_dir: PathBuf,
}

impl DuckDbSource {
    /// Open a DuckDB in-memory connection and bind it to the Parquet files
    /// under `FEATAC_DATA_DIR`.  Returns `None` when the environment
    /// variable is unset or the directory is missing.
    pub fn new() -> Result<Option<Self>> {
        let data_dir = match env::var("FEATAC_DATA_DIR") {
            Ok(dir) if !dir.is_empty() => PathBuf::from(dir),
            _ => {
                tracing::warn!("FEATAC_DATA_DIR not set — skipping historical data source");
                return Ok(None);
            }
        };

        if !data_dir.is_dir() {
            tracing::warn!(
                "FEATAC_DATA_DIR={} does not exist or is not a directory",
                data_dir.display()
            );
            return Ok(None);
        }

        let conn = Connection::open_in_memory()?;
        tracing::info!(
            "Connected DuckDB (in-memory) to Parquet store at {}",
            data_dir.display()
        );

        Ok(Some(Self { conn, data_dir }))
    }

    // ── symbol registry ──────────────────────────────────────────────

    /// Return all registered symbols from `symbols.parquet`, sorted by
    /// name.  Returns an empty vec when the file is missing.
    pub fn get_symbols(&self) -> Result<Vec<String>> {
        let path = self.data_dir.join("symbols.parquet");
        if !path.exists() {
            tracing::warn!("symbols.parquet not found at {}", path.display());
            return Ok(Vec::new());
        }

        let sql = format!(
            "SELECT name FROM read_parquet('{}') ORDER BY name",
            self.quote_path(&path)
        );

        let mut stmt = self.conn.prepare(&sql)?;
        let rows = stmt.query_map([], |row| row.get::<_, String>(0))?;

        let mut symbols = Vec::new();
        for row in rows {
            symbols.push(row?);
        }
        Ok(symbols)
    }

    // ── historical OHLCV bars ────────────────────────────────────────

    /// Load historical OHLCV bars for a symbol (daily data, `interval =
    /// "1d"`).  Scans all market subdirectories (`US/`, `HK/`, …) for
    /// `{market}/historical/{symbol}.parquet`.
    pub fn get_historical_bars(&self, symbol: &str) -> Result<Vec<Bar>> {
        let hist_path = match self.find_symbol_historical(symbol)? {
            Some(p) => p,
            None => {
                return Err(anyhow!(
                    "No historical data for symbol '{}' in {}",
                    symbol,
                    self.data_dir.display()
                ));
            }
        };

        let sql = format!(
            "SELECT timestamp, open, high, low, close, volume \
             FROM read_parquet('{}') \
             WHERE interval = '1d' \
             ORDER BY timestamp ASC",
            self.quote_path(&hist_path)
        );

        let mut stmt = self.conn.prepare(&sql)?;
        let rows = stmt.query_map([], |row| {
            let ts: String = row.get(0)?;
            let open: f64 = row.get(1)?;
            let high: f64 = row.get(2)?;
            let low: f64 = row.get(3)?;
            let close: f64 = row.get(4)?;
            let volume: i64 = row.get(5)?;
            Ok((ts, open, high, low, close, volume))
        })?;

        let mut bars = Vec::new();
        for row in rows {
            let (ts_str, open, high, low, close, volume) = row?;
            let dt = parse_duckdb_timestamp(&ts_str)?;
            bars.push(Bar {
                symbol: symbol.to_string(),
                timestamp: DateTime::from_naive_utc_and_offset(dt, Utc),
                open,
                high,
                low,
                close,
                volume: volume as u64,
            });
        }

        if bars.is_empty() {
            return Err(anyhow!(
                "No historical data (interval='1d') found for symbol '{}' in {}",
                symbol,
                self.data_dir.display()
            ));
        }

        Ok(bars)
    }

    // ── pre-computed TA-Lib features ─────────────────────────────────

    /// Load pre-computed TA-Lib features (OHLCV + all indicator values)
    /// for a symbol.  The indicators stored by `featac indicators` are
    /// pivoted from normalised rows into one `HistoricalFeaturesRow` per
    /// trading day.
    ///
    /// Returns rows sorted ascending by timestamp.
    pub fn get_historical_features(&self, symbol: &str) -> Result<Vec<HistoricalFeaturesRow>> {
        // 1. Locate Parquet files for this symbol.
        let hist_path = match self.find_symbol_historical(symbol)? {
            Some(p) => p,
            None => return Err(anyhow!("No historical data for symbol '{}'", symbol)),
        };
        let ind_path = match self.find_symbol_indicators(symbol)? {
            Some(p) => p,
            None => {
                tracing::warn!(
                    "No indicators Parquet for '{}' — falling back to OHLCV-only",
                    symbol
                );
                return self.get_historical_bars(symbol).map(|bars| {
                    bars.into_iter()
                        .map(|b| HistoricalFeaturesRow {
                            timestamp: b.timestamp,
                            open: b.open,
                            high: b.high,
                            low: b.low,
                            close: b.close,
                            volume: b.volume,
                            indicators: HashMap::new(),
                        })
                        .collect()
                });
            }
        };

        // 2. Load all indicator rows into memory and pivot by timestamp.
        let ind_sql = format!(
            "SELECT CAST(timestamp AS VARCHAR), indicator_name, value \
             FROM read_parquet('{}') \
             WHERE interval = '1d' \
             ORDER BY timestamp ASC",
            self.quote_path(&ind_path)
        );
        let mut stmt = self.conn.prepare(&ind_sql)?;
        let ind_rows = stmt.query_map([], |row| {
            let ts: String = row.get(0)?;
            let name: String = row.get(1)?;
            let value: f64 = row.get(2)?;
            Ok((ts, name, value))
        })?;

        // Pivot: group by timestamp date, collect indicator_name → value.
        let mut pivoted: HashMap<String, HashMap<String, f64>> = HashMap::new();
        let mut timestamps_ordered: Vec<String> = Vec::new();

        for row in ind_rows {
            let (ts_str, name, value) = row?;
            let date_key = ts_str.chars().take(10).collect::<String>(); // "YYYY-MM-DD"
            if !pivoted.contains_key(&date_key) {
                timestamps_ordered.push(date_key.clone());
            }
            pivoted.entry(date_key).or_default().insert(name, value);
        }

        // 3. Load OHLCV rows, merge with pivoted indicators.
        let hist_sql = format!(
            "SELECT CAST(timestamp AS VARCHAR), open, high, low, close, volume \
             FROM read_parquet('{}') \
             WHERE interval = '1d' \
             ORDER BY timestamp ASC",
            self.quote_path(&hist_path)
        );
        let mut stmt = self.conn.prepare(&hist_sql)?;
        let hist_rows = stmt.query_map([], |row| {
            let ts: String = row.get(0)?;
            let open: f64 = row.get(1)?;
            let high: f64 = row.get(2)?;
            let low: f64 = row.get(3)?;
            let close: f64 = row.get(4)?;
            let volume: i64 = row.get(5)?;
            Ok((ts, open, high, low, close, volume))
        })?;

        let mut result: Vec<HistoricalFeaturesRow> = Vec::new();
        for row in hist_rows {
            let (ts_str, open, high, low, close, volume) = row?;
            let dt = parse_duckdb_timestamp(&ts_str)?;
            let date_key = ts_str.chars().take(10).collect::<String>();

            result.push(HistoricalFeaturesRow {
                timestamp: Utc.from_utc_datetime(&dt),
                open,
                high,
                low,
                close,
                volume: volume as u64,
                indicators: pivoted.remove(&date_key).unwrap_or_default(),
            });
        }

        Ok(result)
    }

    // ── helpers ──────────────────────────────────────────────────────

    /// Find the historical Parquet file for a symbol across all market
    /// subdirectories.
    fn find_symbol_historical(&self, symbol: &str) -> Result<Option<PathBuf>> {
        let read_dir = std::fs::read_dir(&self.data_dir)
            .map_err(|e| anyhow!("Cannot read {}: {}", self.data_dir.display(), e))?;

        for entry in read_dir.flatten() {
            let market_path = entry.path();
            if !market_path.is_dir() {
                continue;
            }
            let candidate = market_path.join("historical").join(format!("{}.parquet", symbol));
            if candidate.exists() {
                return Ok(Some(candidate));
            }
        }
        Ok(None)
    }

    /// Find the indicators Parquet file for a symbol across all market
    /// subdirectories.
    fn find_symbol_indicators(&self, symbol: &str) -> Result<Option<PathBuf>> {
        let read_dir = std::fs::read_dir(&self.data_dir)
            .map_err(|e| anyhow!("Cannot read {}: {}", self.data_dir.display(), e))?;

        for entry in read_dir.flatten() {
            let market_path = entry.path();
            if !market_path.is_dir() {
                continue;
            }
            let candidate = market_path.join("indicators").join(format!("{}.parquet", symbol));
            if candidate.exists() {
                return Ok(Some(candidate));
            }
        }
        Ok(None)
    }

    /// Escape a file path for safe embedding in a SQL string.
    fn quote_path(&self, path: &PathBuf) -> String {
        path.to_string_lossy().replace('\'', "''")
    }
}

fn parse_duckdb_timestamp(s: &str) -> Result<NaiveDateTime> {
    NaiveDateTime::parse_from_str(s, "%Y-%m-%d %H:%M:%S")
        .or_else(|_| NaiveDateTime::parse_from_str(s, "%Y-%m-%dT%H:%M:%S"))
        .or_else(|_| {
            chrono::NaiveDate::parse_from_str(s, "%Y-%m-%d")
                .map(|d| d.and_hms_opt(0, 0, 0).unwrap())
        })
        .map_err(|e| anyhow!("Cannot parse DuckDB timestamp '{}': {}", s, e))
}
