---
name: featac-feature
description: >-
  DuckDB Technical Indicators Service — a C++17 service that computes stock
  technical indicators/features (SMA, EMA, RSI, MACD, Bollinger Bands, ATR) from Yahoo/Alpaca
  Finance data, cached in an in-memory/parquet DuckDB database, with REST API and CLI.
---

# featac — DuckDB Technical Indicators Service

**featac** is a lightweight C++ service for computing financial technical indicators.  
It fetches OHLCV data from Yahoo Finance, caches it in an in-memory DuckDB database,
and exposes indicators via both a REST API and a CLI binary.

## Quick Start

### 1. Clone

```bash
git clone <repo-url> featac
cd featac
```

### 2. Install Dependencies (Ubuntu)

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake git curl unzip libcurl4-openssl-dev libssl-dev
```

### 3. Build

CMake will automatically download the pre-built DuckDB static library and source headers — no manual setup needed:

```bash
cd /path/to/featac
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc)
```

> **Automatic DuckDB download:** CMake fetches the DuckDB `v1.5.5` pre-built static library (`libduckdb_static.a`) and source headers from GitHub releases, so no prior installation is required.
>
> **Manual download (offline / CI):** If you prefer to download DuckDB yourself:
> ```bash
> mkdir -p .tmp/duckdb && cd .tmp/duckdb
> curl -fSL https://github.com/duckdb/duckdb/releases/download/v1.5.5/static-libs-linux-amd64.zip \
>   -o duckdb.zip && unzip duckdb.zip && rm duckdb.zip
> mkdir -p .tmp/duckdb-src && cd .tmp/duckdb-src
> curl -fSL https://github.com/duckdb/duckdb/archive/refs/tags/v1.5.5.tar.gz \
>   -o duckdb-src.tar.gz && tar xzf duckdb-src.tar.gz && rm duckdb-src.tar.gz
> cmake -B build -DCMAKE_BUILD_TYPE=Release \
>   -DDUCKDB_DIR=.tmp/duckdb \
>   -DDUCKDB_SRC_DIR=.tmp/duckdb-src/duckdb-1.5.5 \
>   && cmake --build build -j$(nproc)
> ```

### 5. Run via CLI

```bash
# Get indicators (tabular output)
./build/featac indicators AAPL,MSFT \
  --from 2024-01-01 --to 2025-07-01 \
  --indicators SMA20,RSI14,MACD

# Get indicators as JSON
./build/featac indicators AAPL \
  --from 2024-01-01 --to 2025-01-01 \
  --indicators SMA20,RSI14 --json

# Get raw history
./build/featac history AAPL --from 2025-01-01 --to 2025-03-01 --interval 1d

# Use Alpaca data source
./build/featac indicators AAPL \
  --from 2024-01-01 --to 2025-01-01 \
  --indicators SMA20,RSI14 \
  --source alpaca

# Symbol registry management
./build/featac symbols --list                     # See registered symbols + last fetch date
./build/featac symbols --add AAPL,0700.HK         # Register symbols (auto-detect market)
./build/featac symbols --del 0700.HK              # Remove symbol + its Parquet files

# Refresh all symbols — fetches only data since last fetch date
./build/featac indicators --refresh

# Refresh specific symbol since last fetch
./build/featac indicators AAPL --refresh

# Feature catalog management
./build/featac features --list                 # List all available feature columns
./build/featac features --sync                 # Rebuild features table from indicators
```

### 6. Run REST API Server

```bash
./build/featac serve --config config/default.json --port 8080
```

## Environment Variables

| Variable           | Description                                                   |
|--------------------|---------------------------------------------------------------|
| `FEATAC_DATA_DIR`  | Directory for persistent Parquet storage. If unset, uses in-memory cache (data lost on restart). Each symbol gets its own Parquet file under `<market>/historical/` and `<market>/indicators/`. |
| `ALPACA_API_KEY_ID`  | Alpaca API key ID (required when `--source alpaca`). |
| `ALPACA_API_SECRET_KEY` | Alpaca API secret key (required when `--source alpaca`). |

```bash
# Persistent mode — cache survives restarts, stored as per-symbol Parquet files
export FEATAC_DATA_DIR=.data
# Or read from .env
# export $(xargs < .env)
mkdir -p $FEATAC_DATA_DIR
./build/featac serve --config config/default.json --port 8080

# Alpaca data source (requires API keys in .env)
export ALPACA_API_KEY_ID="your_key_id"
export ALPACA_API_SECRET_KEY="your_secret"
./build/featac indicators AAPL --from 2024-01-01 --to 2025-01-01 --source alpaca
```

## Market & Symbol Auto-Detection

Market is auto-detected from the Yahoo Finance symbol suffix when `--market` is omitted:

| Symbol         | Detected market | Directory |
|----------------|-----------------|-----------|
| `AAPL`         | `US` (default)  | `US/`     |
| `0700.HK`      | `HK`            | `HK/`     |
| `600519.SS`    | `CN`            | `CN/`     |
| `9988.T`       | `JP`            | `JP/`     |

Override explicitly with `--market`:

```bash
# Force US market for all symbols
./build/featac indicators AAPL --market us --indicators SMA20
```

## Caching Strategy

Data is cached in an in-memory DuckDB database for fast queries. When `FEATAC_DATA_DIR`
is set, the cache is also persisted to **Parquet files** partitioned by market → symbol:

```
$FEATAC_DATA_DIR/
  US/
    historical/AAPL.parquet     ← per-symbol OHLCV
    indicators/AAPL.parquet     ← per-symbol indicators
  HK/
    historical/0700.HK.parquet
    indicators/0700.HK.parquet
  symbols.parquet               ← symbol ↔ market registry with last_fetch_date
  calendar.parquet              ← (market, interval, timestamp) for all available bars
  cache_tracking.parquet
```

On startup, existing Parquet files are loaded into memory. Every write updates the
corresponding Parquet file, so data survives container restarts.

Use `--refresh` to fetch only data since the last fetch date for all registered symbols
(rather than re-fetching the full history):

## Project Structure

```
src/
  main.cpp              — Entry point (routes to CLI or server mode)
  api/server.cpp/hpp    — HTTP API handlers
  cache/duckdb_manager  — DuckDB cache layer
  cli/cli.cpp/hpp       — CLI argument parsing and dispatch
  fetcher/yahoo_client  — Yahoo Finance HTTP client (libcurl)
  fetcher/alpaca_client — Alpaca Market Data API client (cpp-httplib)
  indicators/calculator — Standard TA indicator engine
  service/indicator_service — Business logic orchestration
  models/types.cpp/hpp  — Data types and parsing
  util/                 — Config, logging, helpers
config/default.json     — Server configuration
```

## API Endpoints

| Endpoint                     | Method | Description                               |
|------------------------------|--------|-------------------------------------------|
| `/api/indicators`            | GET    | Compute/cached indicators for symbols     |
| `/api/indicators/batch`      | POST   | Batch request for multiple symbols        |
| `/api/history`               | GET    | Raw OHLCV history                         |
| `/health`                    | GET    | Health check                              |

**GET `/api/indicators` parameters:**

| Parameter   | Required | Description                                    |
|-------------|----------|------------------------------------------------|
| `symbols`   | Yes      | Comma-separated (e.g. `AAPL,MSFT`)            |
| `from`      | Yes      | Start date `YYYY-MM-DD`                       |
| `to`        | Yes      | End date `YYYY-MM-DD`                         |
| `interval`  | No       | `1d`, `1h`, `15m` (default `1d`)             |
| `market`    | No       | Market code (auto-detected from symbol suffix)| 
| `source`    | No       | Data source: `yf` (Yahoo) or `alpaca` (default `yf`) |
| `indicators`| No       | Comma-separated (default set if omitted)      |
| `sync`      | No       | Rebuild features table from indicators (for `features` command) |

**Supported indicators:** `SMA<N>`, `EMA<N>`, `WMA<N>`, `DEMA<N>`, `TEMA<N>`, `TRIMA<N>`, `KAMA<N>`, `T3<N>`, `RSI<N>`, `CCI<N>`, `ATR<N>`, `NATR<N>`, `ROC<N>`, `ROCP<N>`, `ROCR<N>`, `ROCR100<N>`, `CMO<N>`, `MOM<N>`, `TRIX<N>`, `WILLR<N>`, `ADX<N>`, `ADXR<N>`, `DX<N>`, `MINUS_DI<N>`, `MINUS_DM<N>`, `PLUS_DI<N>`, `PLUS_DM<N>`, `MIDPOINT<N>`, `MIDPRICE<N>`, `CMF<N>`, `AROON<N>`, `AROONOSC<N>`, `MFI<N>`, `LINEARREG<N>`, `STDDEV<N>`, `BOLLINGER<N>`, `ACCBANDS<N>`, `MACD`, `MACDEXT`, `MACDFIX`, `STOCH`, `STOCHF`, `STOCHRSI`, `APO`, `PPO`, `PVO`, `ULTOSC`, `SAR`, `SAREXT`, `OBV`, `AD`, `ADOSC`, `BOP`, `TRANGE`, `NVI`, `PVI`, `MAMA`, `HT_TRENDLINE`, `HT_DCPERIOD`, `HT_DCPHASE`, `HT_PHASOR`, `HT_SINE`, `HT_TRENDMODE`

Default set: `SMA20, EMA50, RSI14, MACD, BOLLINGER20, ATR14`

Run `./build/featac indicators --list` to print the full catalog of 68 indicator types with descriptions.

## Adding a New Indicator

1. Add parsing in `src/models/types.cpp` (`parse_indicator_list()`).
2. Add computation in `src/indicators/calculator.cpp` (`IndicatorCalculator::compute()`).
3. Optionally register default in `config/default.json`.

## Docker

```bash
docker build -f docker/Dockerfile -t featac .
docker run --rm -p 8080:8080 featac
```
