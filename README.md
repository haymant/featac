# DuckDB Technical Indicators Service

A lightweight, high-performance C++ service that provides **technical indicators** for stocks and symbols via **REST API** and **CLI**. Historical OHLCV data is fetched from **Yahoo Finance**, cached in an in-memory **DuckDB** database, and indicators are computed using a **standard TA** engine.

## Quick Start

Run the service in Docker (no persistent volume required):

```bash
docker build -f docker/Dockerfile -t featac .
docker run --rm -p 8080:8080 featac
```

Test the API:

```bash
curl "http://localhost:8080/api/indicators?symbols=AAPL&from=2024-01-01&to=2024-06-01&indicators=SMA20,RSI14"
```

## API Documentation

Base URL: `/api`

### GET `/api/indicators`

Compute or return cached technical indicators.

| Parameter    | Required | Description                                      |
|-------------|----------|--------------------------------------------------|
| `symbols`   | Yes      | Comma-separated symbols (e.g. `AAPL,MSFT`)       |
| `from`      | Yes      | Start date (`YYYY-MM-DD`)                        |
| `to`        | Yes      | End date (`YYYY-MM-DD`)                          |
| `interval`  | No       | Candle interval: `1d`, `1h`, `15m` (default `1d`) |
| `indicators`| No       | Comma-separated list (default set if omitted)    |

**Example:**

```bash
curl "http://localhost:8080/api/indicators?symbols=AAPL,MSFT&from=2024-01-01&to=2025-01-01&indicators=SMA20,EMA50,RSI14,MACD,BOLLINGER20,ATR14"
```

**Response:**

```json
{
  "symbol": "AAPL",
  "interval": "1d",
  "from": "2024-01-01",
  "to": "2025-01-01",
  "data": [
    {
      "date": "2024-06-03",
      "open": 192.9,
      "high": 194.99,
      "low": 192.52,
      "close": 194.03,
      "volume": 50000000,
      "adjusted_close": 194.03,
      "SMA20": 189.45,
      "RSI14": 62.3
    }
  ]
}
```

### GET `/api/history`

Return raw OHLCV history (cached or fetched from Yahoo Finance).

```bash
curl "http://localhost:8080/api/history?symbols=AAPL&from=2025-01-01&to=2025-03-01&interval=1d"
```

### POST `/api/indicators/batch`

Batch request for multiple symbols.

```bash
curl -X POST http://localhost:8080/api/indicators/batch \
  -H "Content-Type: application/json" \
  -d '{
    "symbols": ["AAPL", "MSFT", "GOOGL"],
    "from": "2024-01-01",
    "to": "2025-01-01",
    "interval": "1d",
    "indicators": ["SMA20", "RSI14", "MACD"]
  }'
```

### GET `/health`

Health check endpoint.

## CLI Usage

The same binary supports CLI mode for local queries and scripting.

```bash
# Get indicators (tabular output)
featac indicators AAPL,MSFT \
  --from 2024-01-01 --to 2025-07-01 \
  --indicators SMA20,RSI14,MACD

# Get indicators as JSON
featac indicators AAPL \
  --from 2024-01-01 --to 2025-01-01 \
  --indicators SMA20,RSI14 --json

# Get raw history
featac history AAPL --from 2025-01-01 --to 2025-03-01 --interval 1d

# Feature catalog management
featac features --list                 # List all available feature columns
featac features --sync                 # Rebuild features table from indicators

# Start REST API server
featac serve --config config/default.json --port 8080
```

## Architecture Overview

```
┌─────────────┐     ┌──────────────┐     ┌─────────────────┐
│  REST API   │────▶│   Service    │────▶│  DuckDB Cache   │
│  / CLI      │     │    Layer     │     │ (mem + Parquet) │
└─────────────┘     └──────┬───────┘     └─────────────────┘
                           │
              ┌────────────┼────────────┐
              ▼                         ▼
     ┌────────────────┐        ┌──────────────────┐
     │ Yahoo Finance  │        │ Indicator Engine │
     │   (libcurl)    │        │ (Standard TA)    │
     └────────────────┘        └──────────────────┘
```

| Component        | Technology                          |
|-----------------|-------------------------------------|
| HTTP Server     | [cpp-httplib](https://github.com/yhirose/cpp-httplib) |
| Database        | [DuckDB](https://duckdb.org/) (in-memory + Parquet files) |
| JSON            | [nlohmann/json](https://github.com/nlohmann/json) |
| HTTP Client     | libcurl                             |
| Indicators      | Standard TA C++ engine              |

## Caching Strategy

1. **Request arrives** with symbol(s), date range, interval, and indicators.
2. **Check DuckDB** for cached OHLCV in `historical_data`.
3. **Cache miss** → fetch from Yahoo Finance → store in DuckDB.
4. **Check DuckDB** for pre-computed indicators in `indicators`.
5. **Cache miss** → compute via indicator engine → store in DuckDB.
6. **Return** merged OHLCV + indicator values via SQL query.

DuckDB schema:

- `historical_data(symbol, timestamp, open, high, low, close, volume, adjusted_close, interval)`
- `indicators(symbol, timestamp, indicator_name, value, parameters, interval)`
- `features(name)` — materialised catalog of all available column names (OHLCV + indicators)
- `indicator_meta(name, category, description)` — static catalog of 68 indicator types
- `symbols(symbol, market, last_fetch_date)`
- `calendar(market, interval, timestamp)`
- `cache_tracking(cache_key, from_date, to_date)`

Cache hits typically respond in **sub-100ms**. By default data lives in memory (`:memory:`) and is lost on restart — suitable for stateless Docker deployments.

Set the `FEATAC_DATA_DIR` environment variable to persist data to disk across restarts using **Parquet files** partitioned by market → symbol:

```bash
# Persist cache to Parquet files under .data/
export FEATAC_DATA_DIR=.data
# Or load from .env file
# export $(xargs < .env)
mkdir -p $FEATAC_DATA_DIR
featac serve --config config/default.json
```

```
$FEATAC_DATA_DIR/
  US/
    historical/AAPL.parquet
    indicators/AAPL.parquet
  HK/
    historical/0700.HK.parquet
    indicators/0700.HK.parquet
  symbols.parquet          ← symbol ↔ market registry
  calendar.parquet         ← (market, interval, timestamp) for all available bars
  cache_tracking.parquet
  features.parquet         ← materialised feature column catalog
```

Market is auto-detected from the Yahoo Finance symbol suffix (`0700.HK` → HK,
`600519.SS` → CN, `9988.T` → JP) or defaults to `US` when no suffix is present.
Override explicitly via `--market` or the API `market` parameter.

On startup, existing Parquet files are loaded into the in-memory DuckDB. On each
write, the corresponding per-symbol Parquet file is updated. Data survives restarts.

## Supported Indicators

| Indicator       | Format           | Description                    |
|----------------|------------------|--------------------------------|
| Simple MA      | `SMA20`          | Simple moving average          |
| Exponential MA | `EMA50`          | Exponential moving average     |
| RSI            | `RSI14`          | Relative Strength Index        |
| MACD           | `MACD`           | MACD line, signal, histogram   |
| Bollinger Bands| `BOLLINGER20`    | Upper, mid, lower bands        |
| ATR            | `ATR14`          | Average True Range             |

Default set (when `indicators` is omitted): `SMA20, EMA50, RSI14, MACD, BOLLINGER20, ATR14`

Run `featac indicators --list` to print the full catalog of 68 indicator types with descriptions.

## How to Add New Indicators

1. **Define parsing** in `src/models/types.cpp` — extend `parse_indicator_list()` to recognize your indicator name pattern.

2. **Implement calculation** in `src/indicators/calculator.cpp` — add a new branch in `IndicatorCalculator::compute()` using standard TA formulas.

3. **Register defaults** (optional) in `config/default.json`.

Example — adding a 10-period SMA:

```cpp
// Already supported via SMA10 naming convention — no code changes needed.
// For a new type (e.g. STOCH), add to calculator.cpp:

} else if (spec.type == "STOCH") {
    const auto values = stochastic(bars, spec.period);
    // ...
}
```

Run `featac indicators --list` for the full catalog of all 68 supported indicator types.

## Development Setup

### Prerequisites

- C++17 compiler (GCC 9+ or Clang 10+)
- CMake 3.16+
- libcurl development headers
- Git

### Build locally

```bash
sudo apt-get install build-essential cmake git libcurl4-openssl-dev

git clone <repo-url> featac
cd featac

cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)

# Run server
./build/featac serve --config config/default.json

# CLI example
./build/featac indicators AAPL --from 2024-01-01 --to 2024-06-01 --json
```

### Manual DuckDB download (offline / CI)

CMake automatically downloads the pre-built DuckDB `v1.5.5` static library and source headers from GitHub releases. If you need to download manually:

```bash
# Static library
mkdir -p .tmp/duckdb && cd .tmp/duckdb
curl -fSL https://github.com/duckdb/duckdb/releases/download/v1.5.5/static-libs-linux-amd64.zip \
  -o duckdb.zip && unzip duckdb.zip && rm duckdb.zip

# Source headers
mkdir -p .tmp/duckdb-src && cd .tmp/duckdb-src
curl -fSL https://github.com/duckdb/duckdb/archive/refs/tags/v1.5.5.tar.gz \
  -o duckdb-src.tar.gz && tar xzf duckdb-src.tar.gz && rm duckdb-src.tar.gz

# Build with manual paths
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DDUCKDB_DIR=.tmp/duckdb \
  -DDUCKDB_SRC_DIR=.tmp/duckdb-src/duckdb-1.5.5 \
  && cmake --build build -j$(nproc)
```

Other dependencies (httplib, nlohmann/json) are fetched automatically via CMake FetchContent.

## Docker Build Instructions

```bash
# Build image
docker build -f docker/Dockerfile -t featac .

# Run with custom port
docker run --rm -p 9090:8080 featac serve --port 9090

# Run CLI inside container
docker run --rm featac indicators AAPL \
  --from 2024-01-01 --to 2024-06-01 --indicators SMA20,RSI14 --json
```

The multi-stage Dockerfile produces a lightweight runtime image (~200–300 MB) with only the compiled binary and config.

## Configuration

Edit `config/default.json`:

```json
{
  "host": "0.0.0.0",
  "port": 8080,
  "log_level": "info",
  "default_indicators": ["SMA20", "EMA50", "RSI14", "MACD", "BOLLINGER20", "ATR14"]
}
```

Logs are emitted as structured JSON to stdout.

## Future Extensions

- Additional data vendors (Tiingo, Alpha Vantage) via `src/fetcher/` plugin pattern
- Authentication and rate limiting on REST endpoints

## License

MIT
