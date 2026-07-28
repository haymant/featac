use crate::strategy::FeatureSnapshot;
use std::collections::HashMap;
use std::env;
use std::path::PathBuf;

use anyhow::{Result, anyhow, Context};
use chrono::{DateTime, NaiveDateTime, TimeZone, Utc};
use duckdb::{params, Connection};

// ── Local types (was crate::bar::Bar) ──────────────────────────────

#[derive(Debug, Clone)]
pub struct Bar {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
    pub open: f64,
    pub high: f64,
    pub low: f64,
    pub close: f64,
    pub volume: u64,
}

// ── Local features (was crate::features::Features) ─────────────────

#[derive(Debug, Clone)]
pub struct Features {
    pub symbol: String,
    pub timestamp: DateTime<Utc>,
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
            volatility_20d: None,
        }
    }

    /// Convert into a `FeatureSnapshot` containing ALL indicators.
    pub fn to_feature_snapshot(&self, symbol: &str) -> FeatureSnapshot {
        FeatureSnapshot {
            symbol: symbol.to_string(),
            timestamp: self.timestamp,
            close: self.close,
            indicators: self.indicators.clone(),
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

    /// Return all distinct indicator names available for a symbol.
    /// Returns an empty vec when no indicators Parquet exists.
    pub fn get_indicator_names(&self, symbol: &str) -> Result<Vec<String>> {
        let ind_path = match self.find_symbol_indicators(symbol)? {
            Some(p) => p,
            None => return Ok(Vec::new()),
        };

        let sql = format!(
            "SELECT DISTINCT indicator_name FROM read_parquet('{}') \
             WHERE interval = '1d' ORDER BY indicator_name",
            self.quote_path(&ind_path)
        );

        let mut stmt = self.conn.prepare(&sql)?;
        let rows = stmt.query_map([], |row| row.get::<_, String>(0))?;

        let mut names = Vec::new();
        for row in rows {
            names.push(row?);
        }
        Ok(names)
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

// ── Bar persistence ────────────────────────────────────────────────

/// Detect the market subdirectory for a symbol by scanning
/// `{data_dir}/{market}/historical/{symbol}.parquet`.
fn detect_market(data_dir: &PathBuf, symbol: &str) -> Result<String> {
    let read_dir = std::fs::read_dir(data_dir)
        .context(format!("Cannot read data dir {}", data_dir.display()))?;
    for entry in read_dir.flatten() {
        let market_path = entry.path();
        if !market_path.is_dir() {
            continue;
        }
        let market = market_path
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("");
        let candidate = market_path.join("historical").join(format!("{}.parquet", symbol));
        if candidate.exists() {
            return Ok(market.to_string());
        }
    }
    Err(anyhow!("Cannot find market for symbol '{}' in {}", symbol, data_dir.display()))
}

/// Append (or replace) a single bar into the historical Parquet file for
/// its symbol, and update `cache_tracking.parquet` so the featac CLI sees
/// the new date as already cached (avoiding re-fetch from external source).
pub fn append_bar_to_parquet(bar: &Bar, data_dir: &PathBuf) -> Result<()> {
    let conn = Connection::open_in_memory()?;

    // 1. Create the historical_data table matching the existing schema.
    conn.execute_batch(
        "CREATE TABLE historical_data (
            symbol         VARCHAR NOT NULL,
            timestamp      TIMESTAMP NOT NULL,
            open           DOUBLE,
            high           DOUBLE,
            low            DOUBLE,
            close          DOUBLE,
            volume         BIGINT,
            adjusted_close DOUBLE,
            interval       VARCHAR NOT NULL
        )",
    )
    .context("Failed to create historical_data schema")?;

    // 2. Locate the existing parquet file for this symbol.
    let market = detect_market(data_dir, &bar.symbol)?;
    let hist_dir = data_dir.join(&market).join("historical");
    let hist_path = hist_dir.join(format!("{}.parquet", bar.symbol));
    let hist_path_str = hist_path.to_string_lossy().replace('\'', "''");

    // 3. Load existing data from parquet (if it exists).
    if hist_path.exists() {
        let load_sql = format!(
            "INSERT INTO historical_data SELECT * FROM read_parquet('{}')",
            hist_path_str
        );
        conn.execute(&load_sql, []).context("Failed to load existing parquet")?;
    }

    // 4. Delete any existing row for this symbol+date+interval, then insert.
    let date_str = bar.timestamp.format("%Y-%m-%d").to_string();
    let ts_str = format!("{} 00:00:00", date_str);
    conn.execute(
        "DELETE FROM historical_data \
         WHERE symbol = ?1 AND CAST(timestamp AS DATE) = CAST(?2 AS DATE) AND interval = ?3",
        params![bar.symbol, &date_str, "1d"],
    )
    .context("Failed to remove old bar")?;

    conn.execute(
        "INSERT INTO historical_data \
         (symbol, timestamp, open, high, low, close, volume, adjusted_close, interval) \
         VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)",
        params![
            bar.symbol,
            &ts_str,
            bar.open,
            bar.high,
            bar.low,
            bar.close,
            bar.volume as i64,
            bar.close, // adjusted_close defaults to close
            "1d",
        ],
    )
    .context("Failed to insert bar")?;

    // 5. Remove old parquet and write complete dataset back.
    let _ = std::fs::remove_file(&hist_path);
    let copy_sql = format!(
        "COPY (SELECT * FROM historical_data WHERE symbol = '{}') TO '{}' (FORMAT PARQUET)",
        bar.symbol, hist_path_str
    );
    conn.execute(&copy_sql, []).context("Failed to write parquet")?;

    tracing::info!(
        "Persisted bar to {}",
        hist_path.display()
    );

    // 6. Update cache_tracking.parquet so featac doesn't re-fetch history.
    update_cache_tracking(data_dir, &bar.symbol, "1d", &bar.timestamp)?;

    Ok(())
}

/// Extend the `to_date` in `cache_tracking.parquet` for the given
/// symbol+interval so that the new bar's date is covered.  This prevents
/// the featac CLI from trying to re-fetch historical data from the
/// external source for that date range.
fn update_cache_tracking(
    data_dir: &PathBuf,
    symbol: &str,
    interval: &str,
    new_timestamp: &DateTime<Utc>,
) -> Result<()> {
    let cache_path = data_dir.join("cache_tracking.parquet");
    let new_date = new_timestamp.format("%Y-%m-%d").to_string();

    let conn = Connection::open_in_memory()?;
    conn.execute_batch(
        "CREATE TABLE cache_tracking (
            cache_key  VARCHAR NOT NULL,
            from_date  DATE    NOT NULL,
            to_date    DATE    NOT NULL,
            PRIMARY KEY (cache_key, from_date, to_date)
        )",
    )
    .context("Failed to create cache_tracking schema")?;

    // Load existing tracking.
    if cache_path.exists() {
        let p = cache_path.to_string_lossy().replace('\'', "''");
        conn.execute(&format!("INSERT INTO cache_tracking SELECT * FROM read_parquet('{}')", p), [])
            .context("Failed to load cache_tracking")?;
    }

    // Update every cache_tracking row for this symbol+interval whose
    // current to_date is earlier than the new date.
    let prefix = format!("{}|{}|", symbol, interval);
    conn.execute(
        "UPDATE cache_tracking \
         SET to_date = ?1 \
         WHERE cache_key LIKE ?2 AND to_date < ?1",
        params![new_date, format!("{}%", prefix)],
    )
    .context("Failed to update cache_tracking")?;

    // Write updated tracking back.
    let _ = std::fs::remove_file(&cache_path);
    let p = cache_path.to_string_lossy().replace('\'', "''");
    conn.execute(
        &format!("COPY cache_tracking TO '{}' (FORMAT PARQUET)", p),
        [],
    )
    .context("Failed to write cache_tracking")?;

    tracing::info!("Updated cache_tracking: {} to_date → {}", prefix, new_date);
    Ok(())
}
