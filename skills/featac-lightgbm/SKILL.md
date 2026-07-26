---
name: featac-lightgbm
description: >-
  Train LightGBM models on stock OHLCV + TA-Lib technical indicators
  using featac CLI for feature engineering. No GPU required — CPU-only
  LightGBM is sufficient for learning.
---

# LightGBM + featac: Stock Price Prediction Pipeline

This guide walks through building a complete pipeline:
1. Use **featac** to fetch stock data and compute 129+ TA-Lib indicators
2. Export feature matrix enriched with a forward-return target
3. Train a **LightGBM** regression model to predict future returns
4. Inspect feature importance and tree rules

All intermediate files (training data, model, tree dumps) go into
`.tmp/` to keep the workspace clean.

## 1. Build featac

Follow the [featac skill](../featac/SKILL.md) to build the CLI binary.

Quick recap:

```bash
cd featac
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DDUCKDB_DIR=/tmp/duckdb \
  -DDUCKDB_SRC_DIR=/tmp/duckdb-src/duckdb-1.5.5 \
  && cmake --build build -j$(nproc)
```

## 2. Prepare Training Data with featac

First, register symbols and fetch OHLCV data with the featac CLI.
This populates the DuckDB Parquet cache under `FEATAC_DATA_DIR`:

```bash
export FEATAC_DATA_DIR=.data
mkdir -p $FEATAC_DATA_DIR

# Register symbols (auto-detects market from symbol suffix)
./build/featac symbols --add AAPL,MSFT,GOOGL,AMZN,SPY

# Fetch history and compute all TA-Lib indicators (129+)
# This populates the Parquet cache that train.py will read directly.
./build/featac indicators AAPL,MSFT,GOOGL,AMZN,SPY \
  --from 2015-01-01 --to 2024-12-31 --quiet
```

The data is now cached as Parquet files in:
```
.data/
  symbols.parquet              ← symbol ↔ market registry
  US/historical/{symbol}.parquet   ← OHLCV bars
  US/indicators/{symbol}.parquet   ← 129+ TA-Lib indicators
```

Subsequent runs reuse the cached data — no re-fetching needed.

> **Note:** No CSV export is needed. The training script reads
> directly from these Parquet files using DuckDB Python bindings,
> avoiding all the pitfalls of CSV (column misalignment, dtype
> inference, duplicate headers, shell pipe issues).

## 3. Install LightGBM (CPU)

```bash
# Create a Python virtual environment
uv init
uv venv --python 3.12
source .venv/bin/activate

# Install dependencies (DuckDB, LightGBM, pandas)
uv pip install duckdb lightgbm pandas numpy
```

## 4. Train a Model

```bash
python3 skills/featac-lightgbm/scripts/train.py \
  --model .tmp/model.txt \
  --from 2015-01-01 --to 2024-12-31 \
  --symbols AAPL,MSFT,GOOGL,AMZN,SPY \
  --data-dir .data
```

The `--target` flag controls the prediction horizon (default 1 day):

```bash
# Predict next-day return (noisy)
--target 1

# Predict 5-day forward return (smoother)
--target 5

# Predict 21-day (~monthly) forward return (strongest signal)
--target 21
```

Longer horizons average out daily noise but reduce the number of
training rows (last N days have no target).

### Hyperparameters

All LightGBM hyperparameters can be overridden via CLI flags:

```bash
# Microsoft Qlib Alpha158-style configuration
python3 skills/featac-lightgbm/scripts/train.py \
  --model .tmp/model.txt \
  --from 2020-01-01 --to 2024-12-31 \
  --symbols AAPL,MSFT --data-dir .data \
  --leaves 210 --depth 8 --lr 0.2 \
  --colsample 0.8879 --subsample 0.8789 --bagging-freq 1 \
  --l1 205.7 --l2 580.98
```

Or load all params from a JSON file:

```bash
python3 skills/featac-lightgbm/scripts/train.py ... --config my_params.json
```

| Flag | LightGBM param | Default | Description |
|------|---------------|---------|-------------|
| `--leaves N` | `num_leaves` | 63 | Max leaves per tree |
| `--depth N` | `max_depth` | -1 (unlimited) | Tree depth limit |
| `--lr F` | `learning_rate` | 0.05 | Step size |
| `--rounds N` | `num_boost_round` | 500 | Max trees |
| `--colsample F` | `feature_fraction` | 0.8 | Feature sampling (Qlib: 0.8879) |
| `--subsample F` | `bagging_fraction` | 1.0 | Row sampling (Qlib: 0.8789) |
| `--bagging-freq N` | `bagging_freq` | 0 | Bagging frequency |
| `--l1 F` | `lambda_l1` | 0 | L1 regularization (Qlib: 205.7) |
| `--l2 F` | `lambda_l2` | 0 | L2 regularization (Qlib: 580.98) |
| `--min-data N` | `min_data_in_leaf` | 20 | Min samples per leaf |
| `--early-stop N` | `early_stopping_rounds` | 50 | Early stopping patience |
| `--seed N` | `seed` | 42 | Random seed |

## 5. Inspect Feature Importance & Tree Rules

```bash
python3 skills/featac-lightgbm/scripts/show_importance.py .tmp/aapl_model.txt
```

This prints:
- Top 20 features ranked by **gain** (most predictive splits)
- Root split thresholds (first decision in each tree)
- Structure of the first tree

### Dump all trees as valid JSON with feature map

```bash
python3 skills/featac-lightgbm/scripts/show_importance.py .tmp/aapl_model.txt --dump > .tmp/trees.json
```

The output is structured JSON with a `feature_map` (index → indicator name)
at the top and an array of all trees, so rules are interpretable by index.

### Why Are There Multiple Trees?

LightGBM is a **gradient boosting** algorithm — it builds trees **sequentially**,
not independently. Each new tree tries to correct the errors made by all
previous trees combined.

**How prediction works:**

```
prediction = learning_rate × (tree_0_output + tree_1_output + … + tree_N_output)
```

- **Tree 0** learns the biggest pattern (highest gain).
- **Tree 1** focuses on what Tree 0 got wrong (the residuals).
- **Tree 2** corrects Tree 0 + Tree 1's remaining errors.
- … and so on, typically for 100–500 trees.

Each tree on its own is a weak predictor. The **ensemble** of all trees
together is the strong predictor. This is why you cannot pick "the best tree"
— the strength comes from their sum.

**Early stopping**: Training halts when validation RMSE stops improving,
preventing overfitting while keeping only useful trees.

### Analyzing the Rules with AI

The `trees.json` contains the full ensemble. Feed it to an AI with a
targeted prompt to extract trading insights:

**Prompt 1 — High-level strategy discovery:**

> "I have a LightGBM model trained to predict next-day stock returns from
> TA-Lib technical indicators. The feature_map and all decision trees are
> in the attached JSON. Analyze the ensemble and summarize:
> 1. What trading strategy does this model learn? (e.g. trend-following,
>    mean-reversion, volatility breakout)
> 2. Which 3–5 indicators dominate the decisions and why?
> 3. What are the key threshold rules where the model makes its strongest
>    predictions?
> 4. What are the PROs and CONs of this strategy from a trading perspective?"

**Prompt 2 — Deep-dive into specific rules:**

> "Using the feature_map in the attached trees.json, decode the first
> decision (root split) of each of the top 10 trees by gain. For each
> root split, explain in plain English:
> - What does this threshold mean in trading terms?
> - Under what market conditions would this rule work well?
> - When would this rule fail or give false signals?
> Also check whether the model tends to favour trend-following indicators
> (SMA, EMA) or oscillators (RSI, MACD) — what does that imply about the
> stock's behaviour?"

**Prompt 3 — Critique and improvement:**

> "Given the attached trees.json from a LightGBM model trained on
> AAPL daily data with TA-Lib features:
> - Are there signs of overfitting? (e.g. very deep leaves, split on
>   noise-level gain values)
> - Would this model generalise to other symbols or time periods?
> - What feature engineering changes would you recommend?
> - What are the biggest risks of deploying this model for live trading?"

## 6. Predict on New Data

```bash
# Get fresh indicators
./build/featac indicators AAPL --from 2025-01-01 --to 2025-06-01 --csv > .tmp/fresh.csv

# Score with the trained model
python3 skills/featac-lightgbm/scripts/predict.py .tmp/aapl_model.txt .tmp/fresh.csv
```

Output example:
```
         date  predicted_return
0  2025-01-02          0.000482
1  2025-01-03         -0.000213
2  2025-01-06          0.000751
3  2025-01-07         -0.000124
...
```

`predicted_return` is the model's estimate of the forward return
(close[t+1] - close[t]) / close[t]. A positive value means the model
expects the price to go up; negative means down.

### Interpreting the Predictions with AI

Feed the CSV to an AI with a prompt like this:

> "I have a LightGBM model trained on AAPL daily data with TA-Lib
> technical indicators to predict next-day returns. The attached CSV has
> dates and predicted_return columns. Analyze the predictions:
> 1. What is the overall distribution of predicted returns? (mean, std,
>    min, max, percentile breakdown)
> 2. On what percentage of days does the model predict a positive vs
>    negative return?
> 3. If I traded based on these predictions (long when positive, short
>    when negative), what would be the simulated equity curve?
> 4. What is the Sharpe ratio, max drawdown, and win rate of this
>    hypothetical strategy?
> 5. Are there clusters of wrong predictions? (e.g. model fails around
>    earnings, Fed meetings, or after large gap moves)
> 6. Is the prediction magnitude meaningful? (e.g. are predictions near
>    zero effectively noise, and only strong predictions (>2 std) are
>    actionable?)"

## Tips

- **Temporal split**: Always split train/test chronologically, never shuffle.
- **Multi-symbol**: Concatenate CSV files from different symbols with `cat .tmp/*.csv > .tmp/all.csv`.
- **Target horizon**: Short horizons (`--target 1`) are noisy; longer horizons
  (`--target 5` or `--target 21`) give smoother targets but fewer training rows.
- **Feature selection**: Start with --indicators SMA5,SMA20,RSI14,MACD,ATR14,BOLLINGER20
  before scaling up to all 129 indicators.
- **Overfitting**: Use `num_leaves=31`, `min_data_in_leaf=20`, and
  `lambda_l1=0.1`, `lambda_l2=0.1` for regularization.
- **Clean up**: `.tmp/` is git-ignored; delete it anytime with `rm -rf .tmp/`.


