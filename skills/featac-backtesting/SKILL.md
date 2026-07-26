---
name: featac-backtesting
description: >-
  Backtesting engine for featac — runs trained LightGBM models on historical
  OHLCV + TA-Lib features, generates signals, simulates portfolio trades,
  and outputs performance metrics. Designed for SIT testing and integration
  validation with featac-feature and featac-lightgbm.
---

# featac-backtesting: SIT Testing Guide

This skill defines the **system integration test plan** for the new backtesting
feature. It ensures the backtest engine correctly integrates with:

1. **featac-feature** → feature engineering from OHLCV + TA-Lib indicators
2. **featac-lightgbm** → model training and prediction pipeline
3. **featac-backtesting** → portfolio simulation, trade execution, and reporting

Future modularization will split portfolio/trade/strategy management into
dedicated skills (`featac-portfolio`, `featac-trade`, `featac-strategy`).
For now, these are hard-coded in the backtest engine.

---

## 1. Pre-requisites

- Built `featac` CLI binary (see [featac-feature](../featac-feature/SKILL.md))
- Trained LightGBM model file (`.txt`) from [featac-lightgbm](../featac-lightgbm/SKILL.md)
- Cached OHLCV + indicator data in DuckDB/Parquet

---

## 2. SIT Test Scenarios

### **Scenario A: Single Symbol Backtest**
- **Input**: AAPL features (`.csv`) + trained model (`.txt`)
- **Command**:
  ```bash
  ./build/featac backtest .tmp/model.txt \
    --from 2020-01-01 --to 2024-12-31 \
    --market US --benchmark SPY --topk 1 --cash 100000
  ```
- **Expected**:
  - Predictions generated daily
  - Signals applied (long/flat)
  - Portfolio NAV tracked
  - Performance metrics vs SPY benchmark

### **Scenario B: Multi-Symbol Backtest**
- **Input**: AAPL, MSFT, GOOGL features + trained model
- **Command**:
  ```bash
  ./build/featac backtest .tmp/stocks_model.txt \
    --from 2018-01-01 --to 2024-12-31 \
    --market US --benchmark SPY --topk 3 --cash 1000000
  ```
- **Expected**:
  - Feature alignment across symbols
  - TopK strategy selects 3 symbols daily
  - Portfolio rebalanced
  - Trade log + equity curve output

### **Scenario C: HK Market Backtest**
- **Input**: 0700.HK, 9988.HK features
- **Command**:
  ```bash
  ./build/featac backtest .tmp/hk_model.txt \
    --market HK --benchmark 2800.HK --topk 2 --cash 500000
  ```
- **Expected**:
  - Market calendar alignment
  - Benchmark comparison vs 2800.HK
  - NAV + metrics computed

### **Scenario D: JSON Output for Automation**
- **Command**:
  ```bash
  ./build/featac backtest .tmp/model.txt \
    --from 2020-01-01 --to 2024-12-31 \
    --market US --topk 5 --json --quiet
  ```
- **Expected**:
  - JSON summary with Sharpe, CAGR, Max Drawdown
  - No console logs
  - Suitable for CI/CD integration

---

## 3. SIT Validation Steps

- **Data alignment**: Verify `get_aligned_features()` returns consistent matrices across symbols/dates.
- **Model inference**: Confirm predictions match Python `predict.py` outputs.
- **Signal generation**: Validate TopK strategy ranks correctly by predicted return.
- **Portfolio accounting**: Check cash, positions, NAV updates daily.
- **Performance metrics**: Compare Sharpe, CAGR, drawdown vs benchmark.
- **Output files**: Ensure trade log and NAV CSVs are generated when `--csv` is set.

---

## 4. Known Limitations

- Portfolio/trade/strategy logic is **hard-coded** (TopK long-only).
- No short selling, stop-loss, or advanced risk controls yet.
- Survivorship bias not addressed (symbols must exist in cache).
- Intraday intervals not supported (daily bars only).

---

## 5. Future Extensions

- **featac-portfolio** → modular portfolio/account management
- **featac-trade** → trade execution, slippage/commission models
- **featac-strategy** → pluggable signal strategies (Python/C++ callbacks)
- **Walk-forward analysis** → rolling train/test splits
- **Broker integration** → Alpaca/IBKR paper/live trading

---

## 6. SIT Success Criteria

- Backtest runs end-to-end with no errors
- Predictions, signals, portfolio NAV, and metrics are consistent
- Outputs (CSV/JSON) match expected schema
- Benchmark comparison included
- Integration with featac-feature and featac-lightgbm validated
```

---

This **featac-backtesting SKILL.md** acts as a **system integration test plan**:  
- It references **featac-feature** for indicator generation.  
- It references **featac-lightgbm** for model training.  
- It defines SIT scenarios, validation steps, and success criteria for the new backtesting engine.  

Would you like me to also prepare a **sample SIT run log** showing the expected console + CSV outputs for one of these scenarios (e.g., AAPL single-symbol backtest)?