#!/usr/bin/env python3
"""Train a LightGBM regressor to predict forward returns from TA-Lib features.

Usage:
  python3 scripts/train.py <csv_file> <model_output_path>
"""
import sys
import pandas as pd
import lightgbm as lgb

if len(sys.argv) < 3:
    print("Usage: python3 scripts/train.py <csv_file> <model_output_path>")
    sys.exit(1)

CSV_FILE = sys.argv[1]
MODEL_PATH = sys.argv[2]

df = pd.read_csv(CSV_FILE)
dates = df["date"]
X = df.drop(columns=["date", "target_1d"], errors="ignore")

target_cols = [c for c in df.columns if c.startswith("target_")]
if not target_cols:
    print("No target column found. Use --target N when exporting.")
    sys.exit(1)
y = df[target_cols[0]]

# Drop rows where target is NaN (end of series)
mask = y.notna()
X = X[mask]
y = y[mask]
dates = dates[mask]

# Temporal train/test split
split = int(len(X) * 0.8)
X_train, X_test = X.iloc[:split], X.iloc[split:]
y_train, y_test = y.iloc[:split], y.iloc[split:]

train_data = lgb.Dataset(X_train, label=y_train)
test_data = lgb.Dataset(X_test, label=y_test, reference=train_data)

params = {
    "objective": "regression",
    "metric": "rmse",
    "boosting_type": "gbdt",
    "num_leaves": 63,
    "learning_rate": 0.05,
    "feature_fraction": 0.8,
    "verbosity": -1,
    "seed": 42,
}

model = lgb.train(
    params,
    train_data,
    valid_sets=[test_data],
    num_boost_round=500,
    callbacks=[lgb.early_stopping(50), lgb.log_evaluation(50)],
)

model.save_model(MODEL_PATH)
print(f"\nModel saved to {MODEL_PATH}")
