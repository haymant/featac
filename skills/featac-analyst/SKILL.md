---
name: featac-analyst
description: Systematic framework for diagnosing model performance issues, analyzing backtest abnormalities, and improving LightGBM prediction quality in the featac stock rotation system.
---

# Featac Model Performance Analyst

## Overview

This skill provides a systematic framework for diagnosing **why a LightGBM model trained on TA-Lib indicators fails to produce profitable backtest results**. It covers debugging workflows, data quality checks, cross-sectional feature engineering, and model diagnostics — all specific to the featac environment (C++ backtesting engine, DuckDB Parquet storage, TA-Lib 129 indicator types, LightGBM regression).

---

## 1. Systematic Debugging Checklist

When a backtest produces poor returns (negative excess return vs SPY), run these checks **in order**:

### 1.1 Code Bug Check (quick scan)

| Check | How | Typical Symptom |
|-------|-----|-----------------|
| SELL-before-BUY order | `portfolio.cpp`: are SELLs processed before BUYs in `execute()`? | All BUY orders fail, near-zero position count |
| Floating-point cash comparison | `portfolio.cpp`: is `total_cost > cash_` or `total_cost > cash_ + 1e-6`? | Silent BUY failures on ~30% of days |
| Regex prefix truncation | `types.cpp` `parse_indicator_list`: `ROCR` before `ROCR100`? | Most indicator values NaN, model gets no signal |
| CSV column count mismatch | `main.cpp` `--csv`: header count vs data row count | Parser silently drops or misaligns columns |
| `has_historical_data` gate | `duckdb_manager.cpp`: does it require EXACT range containment? | No training data loaded for boundary dates |
| Positive-only BUY filter | `strategy.hpp`: are only positive predictions allowed? | Buys the "least negative" stock ~90% of the time |

### 1.2 Signal Quality Check

```bash
# How many unique prediction values does the model produce?
awk -F',' 'NR>1{print $3}' signals.csv | sort -u | wc -l

# If this number ≤ number_of_symbols, the model has 0-2 trees.
# A useful model typically has 50-500+ unique values.

# What is the prediction spread across symbols on the same date?
python -c "
import csv
from collections import defaultdict
preds = defaultdict(dict)
with open('signals.csv') as f:
    r = csv.DictReader(f)
    for row in r:
        preds[row['date']][row['symbol']] = float(row['predicted_return'])
spreads = [max(v)-min(v) for v in preds.values() if len(v) > 1]
spreads.sort()
print(f'Median spread: {spreads[len(spreads)//2]:.6f}')
print(f'90th spread:   {spreads[int(len(spreads)*0.9)]:.6f}')
print(f'Dates where spread < 0.00001: {sum(1 for s in spreads if s < 0.00001)}')
"

# If median spread < 0.005 (0.5%), the model cannot meaningfully rank symbols.
# Trading costs ($0.01/share + 0.1% slippage) will dominate any edge.
```

### 1.3 Trade Quality Check

```bash
# Win rate and total P&L
awk -F',' '$3=="SELL"{sum+=$9; if($9>0) wp++; else lp++} \
  END{printf "Wins: %d, Losses: %d, WinRate: %.1f%%, Total: $%.2f\n", \
  wp, lp, 100*wp/(wp+lp), sum}' trades.csv

# Expected: WinRate > 55% for a strategy with edge.
# If WinRate ≈ 50%, the model is guessing randomly.
```

### 1.4 Model Training Check

```bash
# Check training log for early stopping
# Look for: "Early stopping at iteration 1"
# This means NO split improved validation RMSE — model learned nothing.

# If early stopping at 1:
#   1. Features are not predictive of forward returns
#   2. OR there's a data alignment bug (features from wrong dates)
#   3. OR indicators are all NaN (see regex check above)
#   4. OR the target horizon is too short (TRY --target 10 or 20)

# Check number of features
# Look for: "Cols: 209" or similar
# featac generates 209 features (129 CDL + 68 TA + 12 derived)
# If Cols is much smaller, pivot may have failed
```

---

## 2. Root Cause Analysis: TA-Lib Features and Return Predictability

### 2.1 The Fundamental Problem

TA-Lib indicators measure **price pattern shape**, not **asset class identity** or **relative strength**:

| Indicator | VXX (Volatility) | IVV (S&P 500) | TLT (Bonds) |
|-----------|-----------------|---------------|-------------|
| SMA20     | Smooths a downtrend | Smooths an uptrend | Smooths sideways |
| RSI14     | Oscillates 30-70 | Oscillates 40-80 | Oscillates 35-65 |
| BB_width  | High during spikes | Moderate | Moderate |
| MACD      | Crosses zero | Crosses zero | Crosses zero |

**All assets produce similar-looking TA-Lib patterns.** The model sees 18 symbols with RSI=45, SMA20/50 crossovers, and MACD lines that all look alike. It cannot distinguish "this RSI=45 for a falling volatility ETF" from "this RSI=45 for a rising equity ETF" because **it has no cross-sectional context**.

### 2.2 Why Training Stops at Iteration 1

```
LightGBM with objective='regression', boost_from_average=True:
  - Initial prediction = mean(target) for ALL rows
  - First tree tries to find splits that reduce RMSE
  - With absolute TA-Lib features, every symbol looks similar
  - Result: NO split reduces validation RMSE
  - Early stopping at iteration 1
  - Model outputs the global mean for everything
```

With `boost_from_average`, the first tree must find residuals from the global mean. If TA-Lib indicators cluster symbol-independently (all assets have RSI ~50, SMA ~price, etc.), the residuals are random noise → no valid split.

---

## 3. Cross-Sectional Feature Engineering

### 3.1 Concept

Cross-sectional features transform raw indicators into **rank/percentile values compared to other symbols on the same date**. This gives the model the **relative strength context** it needs to rank symbols.

### 3.2 Calculation

For each date $t$ and symbol $s$, indicator $i$:

**Rank**: Position of the indicator value among all symbols on that date, divided by total symbols.

$$ \text{Rank}_{t,s,i} = \frac{\text{count of symbols with } v_{t,*,i} < v_{t,s,i}}{\text{total symbols on date } t} $$

This produces a value in $[0, 1]$, where 0 = lowest, 1 = highest.

**Z-score**: Normalized deviation from the cross-sectional mean on that date.

$$ \text{Z-score}_{t,s,i} = \frac{v_{t,s,i} - \mu_{t,i}}{\sigma_{t,i} + \epsilon} $$

Where $\mu_{t,i}$ is the mean of indicator $i$ across all symbols on date $t$, and $\sigma_{t,i}$ is the standard deviation. $\epsilon$ prevents division by zero when all symbols have the same value.

### 3.3 Why Cross-Sectional Features Help

| Scenario | Absolute Feature | Cross-Sectional Rank |
|----------|-----------------|---------------------|
| SPY has RSI=68 | Looks overbought → bearish | Rank=0.92 → strongest momentum in universe |
| VXX has RSI=32 | Looks oversold → bullish | Rank=0.08 → weakest momentum in universe |
| **Model decision** | Both look like mean-reversion signals | Clearly ranks SPY > VXX for continuation |

The model learns: **"Buy symbols where RSI rank > 0.8"** instead of **"Buy symbols where RSI > 70"** — a much more stable rule that adapts to market regimes automatically.

### 3.4 Implementation

Add to `train.py` after the pivot:

```python
def add_cross_sectional_features(df: pd.DataFrame, indicator_cols: list) -> pd.DataFrame:
    """
    For each date, compute rank (percentile) and z-score for each indicator
    across all symbols. The original absolute values are retained as-is;
    cross-sectional features are ADDED as new columns, doubling the feature set.
    
    Cross-sectional features remove symbol-specific biases and give the model
    relative-strength context it needs to rank symbols for long-only rotation.
    """
    for col in indicator_cols:
        # Rank (0 to 1): where does this symbol rank vs peers on this date?
        rank_col = f"{col}_cs_rank"
        df[rank_col] = df.groupby("date")[col].rank(pct=True)
        
        # Z-score: how many std devs from the cross-sectional mean?
        z_col = f"{col}_cs_zscore"
        means = df.groupby("date")[col].transform("mean")
        stds = df.groupby("date")[col].transform("std").fillna(0) + 1e-8
        df[z_col] = (df[col] - means) / stds
    
    return df
```

This approximately doubles the feature count from ~209 to ~418 (209 originals + 104 rank + 104 z-score, excluding indicators that are constants like CDL patterns with no cross-sectional variance).

### 3.5 Why Not Replace Originals?

Keep **both** absolute and cross-sectional features:

- **Absolute features**: Capture time-series patterns (e.g., "RSI > 70 means overbought for ALL assets")
- **Cross-sectional features**: Capture relative patterns (e.g., "This symbol has the highest RSI today")
- LightGBM handles correlated features well, so the model can learn to weight whichever is more predictive for each indicator

---

## 4. Performance Diagnostic Workflow

### 4.1 Quick Diagnosis (5 minutes)

```bash
# 0. CHECK TARGET HORIZON FIRST — #1 root cause of failure
grep "target" training.log || echo "Check: with what --target was this trained?"
# If target=1 or target=5, RE-TRAIN with --target 10 before any other debugging

# 1. Check if model learned anything
grep "Early stopping" training.log
# → "at iteration 1" means zero predictive power

# 2. Check prediction uniqueness
awk -F',' 'NR>1{print $3}' .tmp/signals.csv | sort -u | wc -l
# Expected for useful model: 20+ unique values
# Expected for failed model: ≤ number of symbols

# 3. Check trade win rate
awk -F',' '$3=="SELL"{if($9>0)w++;else l++}END{printf "%.1f%%\n",100*w/(w+l)}' .tmp/trades.csv
# Expected: >55%
# Random: ~50%
# Bad: <50%

# 4. Check prediction spread (use _predictions.csv not signals.csv)
python3 -c "
import csv
from collections import defaultdict
d = defaultdict(dict)
with open('.tmp/_predictions.csv') as f:
    for r in csv.DictReader(f):
        d[r['date']][r['symbol']] = float(r['predicted_return'])
s = [max(v)-min(v) for v in d.values() if len(v)>1]
s.sort()
print(f'Median daily spread: {s[len(s)//2]:.4f} (need >0.005 for target=1, >0.02 for target=10)')

# Top-1 to Top-2 gap analysis
gaps = []
for date, syms in d.items():
    vals = sorted(syms.values(), reverse=True)
    if len(vals) >= 2:
        gaps.append(vals[0] - vals[1])
gaps.sort()
print(f'Median #1→#2 gap: {gaps[len(gaps)//2]:.6f} (need >0.001)')
"
```

### 4.2 Deep Analysis

```python
import duckdb
import pandas as pd
import numpy as np

con = duckdb.connect(':memory:')

# Check per-indicator variance across symbols
df = con.sql("""
    SELECT symbol, indicator_name,
           AVG(value) as mean_val,
           STDDEV(value) as std_val
    FROM read_parquet('.data/US/indicators/*.parquet')
    WHERE timestamp >= '2024-01-01'
      AND timestamp <= '2024-12-31'
    GROUP BY symbol, indicator_name
""").df()

# Which indicators have the most cross-sectional variance?
cross_sectional_var = df.groupby('indicator_name')['std_val'].std()
print("Top 20 indicators by cross-sectional variance:")
print(cross_sectional_var.nlargest(20))

# If top indicators have very low cross-sectional variance,
# cross-sectional features won't help much
```

### 4.3 Feature Importance Audit

After training with cross-sectional features:

```python
import lightgbm as lgb

model = lgb.Booster(model_file='model.txt')

# Get feature importance
importance = model.feature_importance(importance_type='gain')
names = model.feature_name()
sorted_idx = np.argsort(importance)[::-1]

print("Top 20 features by gain:")
for i in range(20):
    print(f"  {names[sorted_idx[i]]}: {importance[sorted_idx[i]]:.2f}")

# If top features are cross-sectional ranks (e.g., RSI14_cs_rank),
# it confirms the model was missing relative-strength context.
# If top features are still absolute indicators and model still fails,
# the problem lies elsewhere.
```

---

## 5. Common Root Causes and Their Signatures

| Symptom | Most Likely Cause | Fix |
|---------|-------------------|-----|
| Early stopping at 1, ≤N unique preds | No cross-sectional features | Add rank/z-score features |
| Early stopping at 1, all predictions = mean | Data alignment bug | Check symbol coverage, date range, pivot |
| Early stopping at 1-4, win rate ~50% | Target horizon too short | Try `--target 10` or `--target 20` |
| Normal training (>10 trees), high pred spread (>1%), but very negative return | Target horizon mismatch (features predict longer than target) | Increase target to match feature horizon |
| Normal training, narrow pred spread (<0.5%), win rate ~50% | TA-Lib features not predictive at current horizon | Increase `--target` to 10-20 |
| Many trees (50+), win rate ~50% | Training data leakage or look-ahead bias | Check pivot includes only past data at each prediction point |
| Many trees, high win rate (>70%), but negative CAGR | Overfitting to training period | Check test period, reduce complexity |
| Backtest shows 0 trades | SELL-before-BUY order or float epsilon bug | Check `portfolio.cpp` |
| All BUY orders at $0 amount | `total_cost > cash_` without epsilon | Add `+ 1e-6` tolerance |
| High tree count but only ≤N unique preds | `num_leaves` too small relative to symbol count | Increase `--leaves` to 31+ |

---

## 6. The Cross-Sectional Hypothesis

### Statement

> **TA-Lib indicators, computed in isolation per symbol, cannot rank symbols for long-only rotation because they capture price-pattern shape — not relative strength. Cross-sectional rank features are a necessary condition for a rotation strategy to succeed.**

### Why This Is True

1. **TA-Lib indicators are self-referential**: RSI=45 means the same thing (neutral momentum) regardless of whether the asset is SPY or VXX
2. **Long-only rotation requires ranking**: The strategy buys the top K symbols — it doesn't care about absolute signal strength, only relative ranking
3. **Absolute features provide no ranking information**: RSI=45 on SPY and RSI=45 on VXX provide no basis to choose one over the other
4. **Cross-sectional rank directly encodes ranking**: RSI_rank=0.9 says "this symbol is in the top 10% today" — exactly what the strategy needs

---

## 7. Target Horizon Analysis — The #1 Performance Lever

### 7.1 The Insight

The single most impactful parameter is the **forward-return horizon** (`--target`). TA-Lib indicators capture medium-term price patterns (trends, momentum, volatility regimes). These patterns predict longer-dated returns much better than next-day returns.

**Empirical results across target horizons (same 18 ETFs, same period):**

| Target | Horizon | Model Trees | Total Return | Benchmark | Excess Return | Win Rate |
|--------|---------|-------------|-------------|-----------|---------------|----------|
| 1  | 1 day   | 1 tree (early stop) | -16.89% | +0.81% | -17.70% | 48.6% |
| 5  | 1 week  | 4 trees    | -5.78%  | +0.81% | -6.59%  | ~50% |
| **10** | **2 weeks** | **many** | **+25.20%** | **+0.81%** | **+24.39%** | **check** |
| 20 | 1 month  | not tested | —       | —       | —        | —     |

### 7.2 Why Longer Horizons Work Better

**Short target (1-5 days):** The model must predict purely random noise — the one-day return of an asset is dominated by microstructure noise, news, and random order flow. TA-Lib indicators capture none of this.

**Medium target (10+ days):** TA-Lib indicators excel at capturing medium-term trends:
- SMA50 > SMA200 crossover signals a multi-week trend
- RSI staying above 50 for 10+ days confirms sustained momentum
- ADX rising indicates a trending regime that persists 2-4 weeks
- MACD crossing above signal line precedes multi-week moves

The model can learn: *"When VOLUME_rank > 0.7 AND ADX > 25 AND RSI > 60, this symbol will outperform over the next 10 days"* — a pattern that doesn't work for 1-day predictions but does work for 10-day.

### 7.3 How to Diagnose the Right Target Horizon

```bash
# Quick test: train at each horizon and check the validation RMSE
for target in 1 5 10 20 63; do
  python3 skills/featac-lightgbm/scripts/train.py \
    --model .tmp/model_t$target.txt \
    --from 2014-01-01 --to 2024-12-31 \
    --target $target 2>&1 | grep -E "(Cols|Rows|Early|Training)"
done
```

If validation RMSE barely changes from iteration 1 → 500, the target is too short.

### 7.4 Signal-to-Noise Framework

The predictability of forward returns follows an **inverted-U shape** over the time horizon:

```
Predictability
    ↑
    |       /----------------\
    |      /                  \
    |     /                    \
    |    /                      \
    |   /                        \
    |  /                          \
    | /                            \
    +----------------------------------------→ Horizon
     1d   5d    10d     20d     63d    126d
               ↑
          Sweet spot
          for TA-Lib
```

- **Too short (1-5d):** Noise dominates, no signal
- **Sweet spot (10-20d):** TA-Lib patterns align with return horizon
- **Too long (63+):** Patterns decay, regime changes reduce signal

### 7.5 What to Check When target=1 Fails

When `--target 1` fails but `--target 10` succeeds, the diagnosis is:

1. **The model IS working** — it's learning TA-Lib pattern → return relationships
2. **The features are predictive** — just not at daily frequency
3. **No code bug** — the issue is fundamental signal-to-noise ratio
4. **Direction for improvement** — try longer targets, or add higher-frequency features (intraday, order book)

**Always verify with `--target 10` before concluding the model or features are broken.**

---

## 8. Training Tips

### Target Horizon (CRITICAL — #1 Lever)

| Target | Horizon | Signal Quality | When to Use |
|--------|---------|---------------|-------------|
| 1  | Next day | Very poor | Only with cross-sectional features or non-TA features |
| 5  | 1 week  | Poor       | Trending markets only |
| **10** | **2 weeks** | **Good** | **Default starting point** |
| 20 | 1 month | Best       | When 10 isn't enough, or for swing trading |
| 63 | 1 quarter | Excellent | Macro/regime prediction, few trades |

**Always start with `--target 10`.** If excess return > 10%, try optimizing other params. If still negative, increase to 20.

### Symbol Universe Selection
- **Minimum 20 symbols**: Fewer than 20 means ranks are too coarse (5% granularity)
- **Ideally 50-500**: More symbols = finer ranks = better signal
- **Diverse but comparable**: All symbols in the universe should be tradeable under the same strategy constraints (e.g., all liquid US equities)

### Hyperparameter Guidance
```bash
--leaves 31        # Enough leaves to split symbols into rank deciles
--depth -1         # Allow deep trees (LightGBM default)
--lr 0.05          # Conservative learning rate
--rounds 500       # Enough rounds to converge
--early-stop 20    # Standard patience
--seed 42
```

### Date Range
- Train: minimum 3 years (e.g., `--train-from 2020-01-01 --train-to 2022-12-31`)
- Test: minimum 1 year (e.g., `--test-from 2023-01-01 --test-to 2024-12-31`)
- Backtest: separate period (e.g., `--from 2025-01-01 --to 2025-05-31`)
- Cross-sectional ranks need enough symbols × dates to learn generalizable patterns
