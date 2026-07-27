# featac-trade

A Rust trading service MVP that subscribes to Alpaca real-time market data, aggregates bars, generates technical features, produces signals, and places orders.

## Architecture

```
┌─────────────┐     ┌─────────────┐     ┌─────────────┐     ┌─────────────┐
│   Alpaca    │────▶│   Bar       │────▶│  Feature    │────▶│   Model     │
│  WebSocket  │     │ Aggregator  │     │   Engine    │     │  (RSI)      │
└─────────────┘     └─────────────┘     └─────────────┘     └──────┬──────┘
                                                                     │
                              ┌─────────────┐     ┌─────────────┐   │
                              │   SQLite    │◀────│   Storage   │◀──┘
                              │   (logs)    │     │             │
                              └─────────────┘     └──────┬──────┘
                                                         │
                              ┌─────────────┐     ┌──────▼──────┐
                              │   Alpaca    │◀────│  Execution  │
                              │   REST API  │     │   Engine    │
                              └─────────────┘     └─────────────┘
```

## Modules

| Module | Responsibility |
|--------|---------------|
| `data` | Alpaca WebSocket client — trade/quote ingestion |
| `bar` | Time-based bar aggregation (default 5m) |
| `features` | TA indicators: RSI(14), SMA(20), returns, volatility |
| `model` | Rule-based RSI threshold model |
| `signal` | BUY / SELL / HOLD signal generation |
| `strategy` | Pluggable strategies: BuyAndHold, RsiThreshold, TopKDropoff |
| `execution` | Alpaca REST API order submission |
| `storage` | SQLite persistence for orders, signals, features |
| `config` | TOML configuration loader |

## Quick Start

### 1. Prerequisites

- [Rust](https://rustup.rs/) (stable toolchain)
- Alpaca [paper trading](https://alpaca.markets/) API key

### 2. Configure

Copy `config/config.toml` and fill in your Alpaca credentials:

```toml
[alpaca]
api_key = "PKxxxxxxxxxxxxxxxxxx"
api_secret = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
base_url = "https://paper-api.alpaca.markets"
websocket_url = "wss://stream.data.alpaca.markets/v2/iex"

[trade]
watchlist = ["AAPL", "SPY", "QQQ"]
bar_interval_seconds = 300
strategy = "rsi_threshold"
rsi_buy_threshold = 30.0
rsi_sell_threshold = 70.0
```

### 3. Build & Run

```bash
cd featac-trade
cargo build --release
RUST_LOG=featac_trade=info cargo run
```

### 4. Inspect Data

```bash
sqlite3 featac_trade.db

SELECT * FROM orders ORDER BY created_at DESC LIMIT 10;
SELECT * FROM signals ORDER BY timestamp DESC LIMIT 10;
SELECT * FROM features ORDER BY timestamp DESC LIMIT 10;
```

## Strategies

| Strategy | Description |
|----------|-------------|
| `buy_and_hold` | Buys 1 share when close > open |
| `rsi_threshold` | Buys when RSI < 30, sells when RSI > 70 |
| `top_k_dropoff` | Sells underperformers (MVP stub) |

## Extending

- **Replace features**: Swap `FeatureEngine` for a gRPC/HTTP call to `featac-feature` service.
- **ML model**: Implement the `Model` trait with LightGBM or ONNX inference.
- **New strategy**: Implement the `Strategy` trait and register it in `main.rs`.

## License

MIT
