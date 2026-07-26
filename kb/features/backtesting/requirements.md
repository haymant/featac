# Backtesting Engine — Requirements Document

## Overview

Add a backtesting mode to **featac** that iterates through historical OHLCV+feature data
for multiple symbols, scores each bar with a trained LightGBM model, generates trading
signals via a configurable signal strategy, tracks a virtual portfolio, and produces
performance reports with benchmark comparison.

Inspired by the [hikyuu](https://github.com/fasiondog/hikyuu) C++ backtest framework,
but specialized for ML-driven (LightGBM) signal generation on top of featac's existing
129 TA-Lib indicator pipeline.

## Architecture

```
featac backtest ← new CLI subcommand
     │
     ├── 1. Load Model & Symbols
     │      ├── Load .txt LightGBM model file
     │      ├── List registered symbols from DuckDB cache (filter by --market)
     │      └── Load OHLCV + pre-computed indicators for each symbol
     │
     ├── 2. For each bar day t (in chronological order):
     │      ├── Get feature vector for each symbol at day t
     │      ├── Predict next-day return: model.predict(features) → pred[t+1]
     │      ├── onChange(predictions) → SignalSet  ← user-extensible callback
     │      │     └── Default: TopKStrategy — rank by predicted return,
     │      │         long top K, short/flat bottom K
     │      ├── Execute signals → update Portfolio
     │      │     ├── Buy signals: deduct cash, add position
     │      │     ├── Sell signals: add cash, remove position
     │      │     └── Apply slippage/commission model
     │      └── Mark-to-market: record daily NAV
     │
     ├── 3. Compute Performance Metrics
     │      ├── Total Return, CAGR
     │      ├── Sharpe Ratio, Sortino Ratio
     │      ├── Max Drawdown, Calmar Ratio
     │      ├── Win Rate, Profit Factor
     │      └── Benchmark comparison (e.g. SPX buy-hold)
     │
     └── 4. Output
            ├── Daily NAV + equity curve (CSV)
            ├── Trade log (CSV)
            └── Performance summary (table or JSON)
```

## CLI Interface

```bash
featac backtest MODEL_PATH [OPTIONS]
```

### Positional Arguments

| Argument      | Description                                      |
|---------------|--------------------------------------------------|
| `MODEL_PATH`  | Path to the LightGBM model file (.txt)           |

### Options

| Option              | Default       | Description                                                |
|---------------------|---------------|------------------------------------------------------------|
| `--from DATE`       | (earliest)    | Backtest start date (YYYY-MM-DD)                           |
| `--to DATE`         | (latest)      | Backtest end date (YYYY-MM-DD)                             |
| `--market MARKET`   | (all)         | Filter to single market: `US`, `HK`, `CN`, `JP`            |
| `--benchmark SYM`   | `SPY`         | Benchmark symbol for comparison                            |
| `--topk K`          | `5`           | Number of top-ranked symbols to hold long                  |
| `--cash AMOUNT`     | `1000000`     | Starting portfolio cash (USD)                              |
| `--interval INTERVAL` | `1d`        | Candle interval                                            |
| `--source SOURCE`   | `yf`          | Data source: `yf` or `alpaca`                              |
| `--csv DIR`         | (none)        | Output directory for CSV files (trade log, daily NAV)      |
| `--json`            | (false)       | Output performance summary as JSON                         |
| `--quiet`           | (false)       | Suppress log output                                          |
| `--commission PCT`  | `0.001`       | Commission per trade as fraction (e.g. 0.001 = 0.1%)      |
| `--slippage PCT`    | `0.0005`      | Slippage per trade as fraction                              |

### Examples

```bash
# Basic backtest: all US symbols, top-5 long, compare vs SPY
./build/featac backtest .tmp/model.txt \
  --from 2020-01-01 --to 2024-12-31 \
  --market US --benchmark SPY --topk 5 --cash 1000000

# HK market only, with CSV output
./build/featac backtest .tmp/model.txt \
  --from 2018-01-01 --to 2024-12-31 \
  --market HK --benchmark 2800.HK --topk 3 \
  --cash 1000000 --csv .tmp/backtest_results

# JSON output for programmatic consumption
./build/featac backtest .tmp/model.txt \
  --from 2020-01-01 --to 2024-12-31 \
  --market US --topk 5 --json --quiet
```

## Core Components

### 1. Data Provider (existing featac → extend)

Reuse featac's existing caching layer (`DuckDBManager`) to load:

- **Registered symbols** from `symbols` table (filterable by `--market`)
- **OHLCV data** from Parquet per symbol (loaded on demand)
- **Pre-computed indicators** from Parquet per symbol (already computed)

**New requirement:** The backtest engine must be able to iterate all symbols
in lockstep by date — i.e., for each calendar day, get the feature vector
for every symbol. This implies either:

- **Option A (preferred):** Query indicator data aligned by date across all
  symbols, returning a `date → {symbol → feature_vector}` map per day.
- **Option B:** Load all data into memory as columnar structures and iterate
  by index.

**Recommendation:** Implement a `get_aligned_features(market, from, to)` method
on `DuckDBManager` that returns a matrix of features indexed by `(date, symbol)`.

### 2. Model Predictor

A lightweight C++ inference wrapper around the LightGBM model.

**Requirements:**

- Load a CPU LightGBM model from `.txt` file (LightGBM's native text format)
- Accept a feature vector (ordered array of doubles matching training columns)
- Return a single predicted value (predicted forward return)
- Accept a batch of feature vectors (all symbols for a given date) for
  vectorized prediction
- Cache the model in memory for the duration of the backtest

**Implementation options (in priority order):**

| Option | Pros | Cons |
|--------|------|------|
| **A. Python subprocess** | Fastest to implement; reuse `predict.py` | Latency per call; requires Python in PATH |
| **B. C API (`lib_lightgbm.so`)** | Native speed; no Python dependency | Must compile LightGBM as shared lib; linking complexity |
| **C. Batch CSV → Python** | Efficient bulk prediction | Extra I/O; no real-time feel |
| **D. ONNX Runtime** | Portable model format | Extra dependency; conversion step |

**Recommended:** Start with **Option C (batch CSV)** — export each day's feature
vectors to a temp CSV, call `predict.py` once per day (or once for the entire
backtest). This matches the existing LightGBM pipeline and requires zero new
dependencies.

**Long-term:** Option B (native C API) for performance.

### 3. Signal Strategy (onChange Callback)

Inspired by hikyuu's `SignalBase._calculate()` + `Strategy.onChange()`.

The `onChange` callback is called once per bar day with the full set of
predictions across all symbols. It returns a set of trading signals:

```cpp
struct Signal {
    std::string symbol;
    enum Action { BUY, SELL, HOLD, FLATTEN };
    Action action;
    double quantity;       // number of shares (0 = use position sizing)
    double weight;         // portfolio allocation weight (for position sizing)
};

struct SignalContext {
    std::string date;                                          // current bar date
    std::vector<std::pair<std::string, double>> predictions;   // {symbol, predicted_return}
    std::unordered_map<std::string, double> current_prices;    // close prices
    const PortfolioSnapshot& portfolio;                         // current state
};

// Called once per bar day
std::vector<Signal> onChange(const SignalContext& ctx);
```

#### Default Implementation: TopKDropStrategy

A hard-coded strategy (extensible via subclassing/replacement):

```
TopKDropStrategy:
  1. Sort all symbols by predicted_return descending
  2. Top K symbols → BUY signals (enter/scale into long positions)
  3. Remaining symbols with existing positions → SELL signals (exit)
  4. Optionally: Bottom K symbols → SHORT signals (if shorting enabled)
```

**Configuration:**
- `K` = number of top symbols to hold (default 5, configurable via `--topk`)
- `rebalance_freq` = how often to re-rank (default: daily = every bar)
- `max_positions` = maximum concurrent long positions (default = K)
- `position_sizing` = equal weight (default), or proportional to rank

**Extensibility:** The strategy should be a swappable component (abstract base
class or function pointer), so users can provide their own `onChange` logic
via:
1. A C++ plugin/override (future)
2. A Python callback script (near-term)
3. A config DSL (long-term)

### 4. Portfolio / Account Management

Inspired by hikyuu's `TradeManager`. Tracks cash, positions, and daily P&L.

```cpp
class Portfolio {
public:
    Portfolio(double init_cash);

    // Execute a set of signals for a given date
    void execute(const std::vector<Signal>& signals,
                 const std::unordered_map<std::string, double>& prices,
                 double commission_pct, double slippage_pct);

    // Mark-to-market at end of day
    void mark_to_market(const std::unordered_map<std::string, double>& prices);

    // Accessors
    double cash() const;
    double market_value() const;      // sum(position.size * price)
    double nav() const;               // cash + market_value
    double total_return_pct() const;
    const std::vector<TradeRecord>& trades() const;
    const std::vector<DailyNav>& daily_navs() const;
};
```

**TradeRecord structure:**

| Field       | Description                        |
|-------------|------------------------------------|
| `date`      | Execution date                     |
| `symbol`    | Symbol traded                      |
| `action`    | BUY or SELL                        |
| `price`     | Execution price (with slippage)    |
| `shares`    | Number of shares                   |
| `value`     | Total trade value (price × shares) |
| `commission`| Commission paid                    |
| `slippage`  | Slippage cost                      |
| `pnl`       | Realized P&L (SELL only)           |

**DailyNav structure:**

| Field           | Description                    |
|-----------------|--------------------------------|
| `date`          | Date                           |
| `cash`          | Cash balance                   |
| `market_value`  | Position mark-to-market value  |
| `nav`           | Net asset value (cash + MV)    |
| `daily_return`  | (NAV[t] - NAV[t-1]) / NAV[t-1] |
| `benchmark_nav` | Benchmark NAV (normalized)     |
| `positions`     | Count of open positions        |

### 5. Benchmark Tracking

Download benchmark symbol historical data (e.g. `SPY` or `^GSPC` for S&P 500)
using the existing fetcher, normalized to start at the same initial NAV as
the portfolio.

**Requirements:**
- Auto-fetch benchmark data if not cached (reuse `ensure_history`)
- Normalize benchmark NAV to match portfolio starting NAV
- Track benchmark alongside portfolio in `DailyNav`
- Include benchmark comparison in performance metrics

### 6. Performance Metrics

Inspired by hikyuu's `Performance` class (48 metrics), but streamlined to
the most essential for ML-driven strategies:

#### Core Metrics

| Metric              | Formula / Description                                |
|---------------------|------------------------------------------------------|
| Total Return %      | `(nav_end - nav_start) / nav_start × 100`            |
| Benchmark Return %  | Same for benchmark symbol                             |
| Excess Return %     | Portfolio return − Benchmark return                   |
| CAGR %              | `(nav_end/nav_start)^(252/days) - 1`                 |
| Volatility (ann.)   | `std(daily_returns) × sqrt(252)`                     |
| Sharpe Ratio        | `mean(daily_returns) / std(daily_returns) × sqrt(252)` (assumes 0% risk-free) |
| Sortino Ratio       | `mean(daily_returns) / std(negative_daily_returns) × sqrt(252)` |
| Max Drawdown %      | Maximum peak-to-trough decline in NAV                  |
| Calmar Ratio        | `CAGR / max_drawdown` (absolute value)               |
| Win Rate %          | `winning_trades / total_trades × 100`                |
| Profit Factor       | `gross_profit / gross_loss`                          |
| Avg Win / Avg Loss  | `mean(winning_pnl) / mean(losing_pnl)`               |
| Total Trades        | Count of all executed trades                          |
| Avg Holding Days    | Average days positions are held                        |
| Position Sizing Avg | Average fraction of portfolio per position             |

#### Risk Metrics

| Metric              | Description                                           |
|---------------------|-------------------------------------------------------|
| VaR (95%)           | 5th percentile of daily returns                        |
| CVaR (95%)          | Mean of returns below 5th percentile                   |
| Hit Rate %          | Percentage of days with positive portfolio return       |
| Best Day % / Worst Day % | Max/min daily return                                |
| Recovery Factor     | Total return / max drawdown (absolute value)            |
| Ulcer Index         | sqrt(mean(squared_drawdowns))                          |

#### Benchmark-Relative Metrics

| Metric              | Description                                           |
|---------------------|-------------------------------------------------------|
| Alpha               | Portfolio return − (benchmark_return × beta)           |
| Beta                | Cov(port_returns, bench_returns) / Var(bench_returns)  |
| Correlation         | Correlation coefficient between port and bench returns |
| Tracking Error      | std(excess_returns) × sqrt(252)                        |
| Information Ratio   | mean(excess_returns) / std(excess_returns) × sqrt(252)  |

### 7. Output Formats

#### Performance Summary (Table or JSON)

When `--json` is not specified, print a markdown table:

```
| Metric                | Portfolio | Benchmark (SPY) |
|-----------------------|-----------|-----------------|
| Total Return %        | +23.45    | +18.21          |
| CAGR %                | +5.42     | +4.27           |
| Sharpe Ratio          | 0.89      | 0.74            |
| Max Drawdown %        | -12.34    | -15.67          |
| Win Rate %            | 58.3      | —               |
| ...                   |           |                 |
```

With `--json`, output a JSON object with all metrics.

#### Trade Log (CSV, when `--csv DIR` is given)

```
date,symbol,action,price,shares,value,commission,slippage,pnl
2020-01-15,AAPL,BUY,312.45,320,99984.00,99.98,15.62,
2020-03-12,AAPL,SELL,280.10,320,89632.00,89.63,14.01,-10466.61
...
```

#### Daily NAV (CSV, when `--csv DIR` is given)

```
date,cash,market_value,nav,daily_return,benchmark_nav,positions
2020-01-02,1000000.00,0.00,1000000.00,0.0000,1000000.00,0
2020-01-03,900000.00,98750.00,998750.00,-0.0013,997500.00,3
...
```

## Data Flow (per bar day)

```
For each day t in [from_date, to_date]:
    │
    ├── 1. Get close prices for all symbols at day t
    │
    ├── 2. Get feature vector for each symbol at day t
    │     (pre-computed indicators from DuckDB cache)
    │
    ├── 3. Align features into a feature matrix:
    │     rows = symbols, columns = indicator columns
    │
    ├── 4. Predict: model.predict(feature_matrix) → predicted_returns[]
    │     (via batch CSV → Python predict.py, or native C API)
    │
    ├── 5. onChange(predictions, prices, portfolio) → SignalSet
    │     (TopKDropStrategy ranks by predicted_return, generates signals)
    │
    ├── 6. portfolio.execute(signals, prices, commission, slippage)
    │
    └── 7. portfolio.mark_to_market(prices)
          → record DailyNav
```

## Implementation Plan

### Phase 1 — Core Engine (this PR)

| Component | Files | Description |
|-----------|-------|-------------|
| CLI + args  | `src/cli/cli.hpp/cpp`, `src/main.cpp` | Add `backtest` subcommand, parse options |
| Model predictor | `src/predictor/model_predictor.hpp/cpp` | Load LightGBM model, batch predict via CSV→Python |
| Portfolio     | `src/backtest/portfolio.hpp/cpp` | Cash, positions, trade execution, MTM |
| Signal strategy | `src/backtest/topk_strategy.hpp/cpp` | Default top-K drop signal generator |
| Aligned data  | `src/cache/duckdb_manager.hpp/cpp` | `get_aligned_features()` method |
| Backtest engine | `src/backtest/engine.hpp/cpp` | Orchestrate per-bar loop |
| Performance   | `src/backtest/performance.hpp/cpp` | Metrics calculation |

### Phase 2 — Enhancements (future)

| Feature | Description |
|---------|-------------|
| Python callback strategy | User provides a Python script as `onChange` |
| Multi-period rebalance | Configurable rebalance frequency (weekly, monthly) |
| Short selling | Enable SHORT signals in strategy |
| Risk controls | Position limits, stop-loss, max drawdown halt |
| Broker API integration | Execute signals on Alpaca/IBKR for paper/live trading |
| Walk-forward analysis | Rolling train/test periods |
| Multi-model ensemble | Combine predictions from multiple models |
| Feature importance per period | Track which features drive decisions over time |

## Dependencies (new)

| Dependency | Purpose | Phase |
|------------|---------|-------|
| Python 3 + pandas | Batch prediction via `predict.py` script | Phase 1 |
| LightGBM model (.txt) | Pre-trained model from `train.py` | Phase 1 |
| (Future) lib_lightgbm.so | Native C API for prediction | Phase 2 |

No new C++ library dependencies for Phase 1 — the heavy lifting is done by
the existing Python prediction script.

## Relationship to hikyuu

This backtesting engine is **not** a port of hikyuu. Key differences:

| Aspect | hikyuu | featac backtest |
|--------|--------|----------------|
| **Signal source** | Rule-based indicators (SG) | ML model (LightGBM) |
| **Signal generation** | Per-symbol `_calculate()` | Cross-symbol ranking by predicted return |
| **Portfolio management** | TradeManager per System | Single Portfolio across all symbols |
| **Position sizing** | MoneyManager (per-system) | Equal-weight top-K allocation |
| **Extensions** | C++ subclass + Python binding | Python callback script + C++ plugin |
| **Data source** | Local HDF5 files | Yahoo Finance / Alpaca (cached to Parquet) |
| **Execution model** | Bar-by-bar with delay support | Bar-by-bar, immediate execution |

The design borrows hikyuu's **concepts** (onChange callback, modular signal
strategy, trade manager, performance metrics) but simplifies for the
ML-driven use case where signals come from a single model applied across
many symbols simultaneously.

## Open Questions / Design Decisions

1. **Prediction frequency:** Predict once per day (at close) or support intraday?
   → Start with daily (1d interval). Intraday can be added later.

2. **Look-ahead bias:** Ensure features only use data available at prediction time.
   TA-Lib indicators that look forward (e.g. moving averages) are fine —
   they're computed from past data only. The `target_Nd` column must never
   leak into features. Strict enforcement: the feature set for day t must
   only include indicators computed from `close[0..t]`.

3. **Survival bias:** Backtesting only symbols that exist today overstates
   returns. For now, acknowledge this limitation. A proper survivorship-bias-free
   dataset is a future enhancement.

4. **Delisted symbols:** If a symbol is missing data for a date range (delisted,
   IPO not yet listed), exclude it from the universe for those days.

5. **Holiday alignment:** Different markets have different trading calendars.
   For multi-market portfolios, align by actual trading days per symbol.
   For single-market (`--market`), use that market's calendar.
