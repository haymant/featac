Generate a rust project MVP which works e2e, based on draft:
Here’s a **detailed design draft in Markdown** for your Rust project `featac-trade`. It outlines the architecture, modules, and flow for subscribing to Alpaca data, aggregating bars, generating features, signals, strategies, and placing orders.

---

# `featac-trade` — Rust Project Design

## 📐 Overview
A Rust trading service that:
1. Subscribes to **Alpaca WebSocket realtime data** for a configurable watchlist.  
2. Aggregates ticks into **bars** (default: 5 minutes, configurable).  
3. Generates **dummy historical OHLCV + features** (to be replaced by `featac-feature` service).  
4. Processes data with a **model** (RSI, LightGBM, etc.).  
5. Generates **signals**.  
6. Executes **strategies** (buy‑and‑hold, top‑k dropoff, etc.).  
7. Creates and places **orders** via Alpaca.  
8. Persists orders to storage.

---

## 🏗 Architecture

### Core Modules
- **data**  
  - WebSocket client for Alpaca.  
  - Trade/quote ingestion.  
  - Bar aggregation (`BarAggregator`).  

- **features**  
  - Dummy OHLCV + TA indicators (RSI, SMA, MACD).  
  - Later replaced by `featac-feature` service call.  

- **model**  
  - Rule‑based (e.g., RSI threshold).  
  - Extendable to ML models (LightGBM).  

- **signal**  
  - Converts model outputs into BUY/SELL/HOLD signals.  

- **strategy**  
  - Configurable strategies:  
    - Buy‑and‑Hold  
    - Top‑K Dropoff  
    - Future: portfolio/trade/strategy modules (`featac-portfolio`, `featac-trade`, `featac-strategy`).  

- **execution**  
  - Order creation (`OrderFactory`).  
  - Alpaca REST client for order placement.  

- **storage**  
  - Persist orders (SQLite/Postgres/Parquet).  
  - Append logs for audit.  

---

## 🔄 Data Flow

1. **Realtime Data**  
   - Connect to Alpaca WebSocket.  
   - Subscribe to watchlist (e.g., `["AAPL", "SPY", "QQQ"]`).  

2. **Bar Aggregation**  
   - Group trades into bars every 5 minutes.  
   - Also aggregate into daily bars.  

3. **Feature Generation**  
   - Append last day’s bar to dummy dataset.  
   - Compute TA indicators (RSI, SMA, MACD).  
   - Replace with `featac-feature` service later.  

4. **Model Processing**  
   - Evaluate conditions (e.g., RSI < 30 → BUY).  
   - Extend to ML inference (LightGBM).  

5. **Signal Generation**  
   - Convert model outputs into actionable signals.  

6. **Strategy Execution**  
   - Apply strategy rules (buy‑and‑hold, top‑k dropoff).  
   - Decide portfolio allocation.  

7. **Order Creation**  
   - Build order objects (market, limit).  
   - Attach metadata (instrument, qty, side).  

8. **Order Placement**  
   - Submit orders via Alpaca REST API.  
   - Handle confirmations, errors, retries.  

9. **Persistence**  
   - Log orders to DB.  
   - Store signals + features for SIT testing.  

---

## ⚙️ Example Config (`config.toml`)
```toml
[alpaca]
api_key = "YOUR_KEY"
api_secret = "YOUR_SECRET"
base_url = "https://paper-api.alpaca.markets"

[trade]
watchlist = ["AAPL", "SPY", "QQQ"]
bar_interval = "5m"
strategy = "buy_and_hold"
```

---

## 🧩 Example Strategy Trait
```rust
trait Strategy {
    fn on_bar(&mut self, bar: Bar) -> Option<Order>;
}

struct BuyAndHoldStrategy;

impl Strategy for BuyAndHoldStrategy {
    fn on_bar(&mut self, bar: Bar) -> Option<Order> {
        if bar.close > bar.open {
            Some(Order::market_buy("AAPL", 1))
        } else {
            None
        }
    }
}
```

---

## 🚀 Next Steps
- Implement **data ingestion** with Alpaca WebSocket.  
- Build **bar aggregator** for 5m + daily bars.  
- Add **feature generation** (dummy → service call).  
- Wire **strategy execution** to Alpaca order placement.  
- Persist orders with **storage module**.  

---

Here’s a **scaffolded Cargo project layout** for your Rust trading service `featac-trade`. This design shows how to organize modules, responsibilities, and flow so you can start coding immediately.

---

# `featac-trade` — Cargo Project Layout

## 📂 Directory Structure
```
featac-trade/
├── Cargo.toml
├── src/
│   ├── main.rs
│   ├── config.rs
│   ├── data.rs
│   ├── bar.rs
│   ├── features.rs
│   ├── model.rs
│   ├── signal.rs
│   ├── strategy.rs
│   ├── order.rs
│   ├── execution.rs
│   ├── storage.rs
│   └── utils.rs
└── config/
    └── config.toml
```

---

## ⚙️ Cargo.toml (Dependencies)
```toml
[package]
name = "featac-trade"
version = "0.1.0"
edition = "2021"

[dependencies]
tokio = { version = "1", features = ["full"] }
serde = { version = "1", features = ["derive"] }
serde_json = "1"
reqwest = { version = "0.11", features = ["json", "tls"] }
tokio-tungstenite = "0.20"
futures = "0.3"
chrono = "0.4"
ta = "0.5" # technical analysis indicators
sqlx = { version = "0.7", features = ["sqlite", "chrono", "macros"] }
anyhow = "1"
```

---

## 🧩 Module Responsibilities

- **main.rs**  
  Entry point. Loads config, starts async runtime, spawns tasks.

- **config.rs**  
  Reads `config.toml` (watchlist, bar interval, strategy type).

- **data.rs**  
  Alpaca WebSocket client. Subscribes to trades/quotes for watchlist.

- **bar.rs**  
  `BarAggregator` for configurable intervals (default 5m). Produces daily bars.

- **features.rs**  
  Generates dummy OHLCV + TA indicators (RSI, SMA, MACD). Later replaced by `featac-feature` service call.

- **model.rs**  
  Processes features. Rule‑based (RSI threshold) or ML (LightGBM).

- **signal.rs**  
  Converts model outputs into BUY/SELL/HOLD signals.

- **strategy.rs**  
  Configurable strategies (buy‑and‑hold, top‑k dropoff). Applies signals to portfolio logic.

- **order.rs**  
  Defines `Order` struct, factory methods (market, limit).

- **execution.rs**  
  Alpaca REST client. Places orders, handles responses.

- **storage.rs**  
  Persists orders/signals/features into SQLite/Postgres.

- **utils.rs**  
  Helper functions (logging, error handling).

---

## 🔄 Example Flow in `main.rs`
```rust
#[tokio::main]
async fn main() -> anyhow::Result<()> {
    // 1. Load config
    let cfg = config::load("config/config.toml")?;

    // 2. Connect to Alpaca WebSocket
    let mut ws = data::connect(&cfg.alpaca).await?;

    // 3. Spawn bar aggregation task
    let bar_spec = bar::BarSpecification::new(cfg.trade.bar_interval);
    let mut aggregator = bar::BarAggregator::new(bar_spec);

    // 4. Process incoming trades
    while let Some(trade) = ws.next().await {
        aggregator.on_trade(trade);

        if let Some(bar) = aggregator.try_emit_bar() {
            // 5. Generate features
            let features = features::compute(&bar);

            // 6. Run model
            let signal = model::evaluate(&features);

            // 7. Apply strategy
            if let Some(order) = strategy::apply(&signal, &cfg.strategy) {
                // 8. Place order
                execution::submit_order(&cfg.alpaca, order).await?;

                // 9. Persist order
                storage::save_order(order).await?;
            }
        }
    }

    Ok(())
}
```

---

enhance featac-trade:
0. add duckdb for rust dependency
1. make trade watchlist optional.  if #file:config.toml  doesn't give trade->watchlist, featac-trade should use all symbols from featac-features, i.e., look into duckdb symbols table, same with what is done by `./build/featac symbols --list `
2. other than listen to websocket realtime data and aggregate bar data to proceed, let's enhance to do this at code start: execute same workflow, except that data is from historcal data persisted already, to apply model to OHLCV + features history, and generate signal based on final close prices of the watchlist so on so forth. the historical data is from duckdb too, which is prepared using command such as `./build/featac indicators  VXX,SLV,IAU,USO,SMH,QQQ --from 2000-01-01 --to 2026-07-24`

refer to #file:SKILL.md  , and #file:featac-feature , the duckdb contain prebuilt ta-lib features. Did you include these features instead of 依次喂入 FeatureEngine 预热 RSI/SMA 等指标? you could refer to how does featac-feature pivot these features which are save one as a row