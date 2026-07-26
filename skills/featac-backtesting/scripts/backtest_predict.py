#!/usr/bin/env python3
"""Batch prediction for featac backtesting engine.

Reads a CSV with columns: date,symbol,feat1,feat2,...
Aligns features to match the LightGBM model's expected feature set,
predicts returns, and outputs date,symbol,predicted_return.

Usage:
  python3 backtest_predict.py model.txt features.csv predictions.csv
"""
import sys
import pandas as pd
import lightgbm as lgb

MODEL_FILE = sys.argv[1]
CSV_FILE = sys.argv[2]
OUTPUT_FILE = sys.argv[3]

model = lgb.Booster(model_file=MODEL_FILE)
data = pd.read_csv(CSV_FILE)

# Keep identifiers, drop them from features
identifiers = data[["date", "symbol"]].copy()
X = data.drop(columns=["date", "symbol"], errors="ignore")

# Align columns to exactly match what the model expects
expected = model.feature_name()
for col in expected:
    if col not in X.columns:
        X[col] = 0.0
X = X[[c for c in expected if c in X.columns]]

preds = model.predict(X)

result = identifiers.copy()
result["predicted_return"] = preds
result.to_csv(OUTPUT_FILE, index=False)
print(f"Predicted {len(result)} rows -> {OUTPUT_FILE}", file=sys.stderr)
