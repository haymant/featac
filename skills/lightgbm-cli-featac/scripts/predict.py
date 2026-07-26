#!/usr/bin/env python3
"""Score fresh CSV data with a trained LightGBM model.

Aligns the fresh data columns to match the model's expected feature set
(missing features are filled with 0, extra columns are dropped).

Usage:
  python3 scripts/predict.py featac_model.txt fresh_data.csv
"""
import sys
import pandas as pd
import lightgbm as lgb

MODEL_FILE = sys.argv[1] if len(sys.argv) > 1 else "featac_model.txt"
CSV_FILE = sys.argv[2] if len(sys.argv) > 2 else "fresh.csv"

model = lgb.Booster(model_file=MODEL_FILE)
fresh = pd.read_csv(CSV_FILE)

# Extract features: drop non-feature columns
X_fresh = fresh.drop(columns=["date"], errors="ignore")

# Align columns to exactly match what the model expects
expected = model.feature_name()
for col in expected:
    if col not in X_fresh.columns:
        X_fresh[col] = 0.0  # fill missing with 0
# Drop any columns the model doesn't know about
X_fresh = X_fresh[[c for c in expected if c in X_fresh.columns]]

preds = model.predict(X_fresh)

result = pd.DataFrame({"date": fresh["date"], "predicted_return": preds})
print(result.head(10))
