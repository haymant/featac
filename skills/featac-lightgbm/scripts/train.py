#!/usr/bin/env python3
"""Train a LightGBM model directly from DuckDB Parquet cache.

Usage:
  python3 scripts/train.py --model model.txt \\
    --from 2020-01-01 --to 2024-12-31 \\
    --symbols AAPL,MSFT --data-dir .data

If --symbols is omitted, uses all symbols from the symbols registry.
"""
import argparse
import json
import sys

import duckdb
import lightgbm as lgb
import pandas as pd


def parse_args():
    p = argparse.ArgumentParser(formatter_class=argparse.RawDescriptionHelpFormatter,
        description="Train LightGBM on stock features from DuckDB Parquet cache",
        epilog="""Hyperparameter examples (from Microsoft Qlib Alpha158):
  --leaves 210 --depth 8 --lr 0.2 --colsample 0.8879 --subsample 0.8789
  --l1 205.7 --l2 580.98

All hyperparameters can also be loaded from a JSON file via --config.
""")
    # Data
    p.add_argument("--model", required=True)
    p.add_argument("--from", dest="from_date", required=True)
    p.add_argument("--to", dest="to_date", required=True)
    p.add_argument("--symbols", help="Comma-separated (default: all)")
    p.add_argument("--data-dir", default=".data")
    p.add_argument("--target", type=int, default=1,
        help="Forward-return horizon in days (default: 1). "
             "1 = next-day return, 5 = weekly, 21 = monthly. "
             "Longer horizons have stronger signal but fewer training rows.")

    # Train/test date ranges (Qlib-style).
    # If omitted, uses 80/20 temporal split of full range.
    p.add_argument("--train-from", help="Training start (default: --from)")
    p.add_argument("--train-to", help="Training end (default: 80% date split)")
    p.add_argument("--test-from", help="Test start (default: --train-to + 1 day)")
    p.add_argument("--test-to", help="Test end (default: --to)")

    # Hyperparameters (matching LightGBM/Qlib naming)
    hp = p.add_argument_group("hyperparameters")
    hp.add_argument("--config", help="JSON file with all hyperparameters")
    hp.add_argument("--leaves", type=int, default=63, help="num_leaves (default: 63)")
    hp.add_argument("--depth", type=int, default=-1, help="max_depth (-1 = unlimited)")
    hp.add_argument("--lr", type=float, default=0.05, help="learning_rate")
    hp.add_argument("--rounds", type=int, default=500, help="num_boost_round")
    hp.add_argument("--colsample", type=float, default=0.8, help="feature_fraction (colsample_bytree)")
    hp.add_argument("--subsample", type=float, default=1.0, help="bagging_fraction (subsample); requires --bagging-freq > 0")
    hp.add_argument("--bagging-freq", type=int, default=0, help="bagging_freq (0 = no bagging)")
    hp.add_argument("--l1", type=float, default=0.0, help="lambda_l1 regularization")
    hp.add_argument("--l2", type=float, default=0.0, help="lambda_l2 regularization")
    hp.add_argument("--min-data", type=int, default=20, help="min_data_in_leaf")
    hp.add_argument("--early-stop", type=int, default=50, help="early_stopping_rounds")
    hp.add_argument("--seed", type=int, default=42)
    return p.parse_args()


def load_hp(args):
    """Build LightGBM params dict from args, optionally from --config JSON."""
    if args.config:
        with open(args.config) as f:
            cfg = json.load(f)
        # Unwrap nested section if present
        if "lightgbm" in cfg:
            cfg = cfg["lightgbm"]
        # Map Qlib-style names to LightGBM
        mapping = {
            "learning_rate": "lr", "num_leaves": "leaves", "max_depth": "depth",
            "feature_fraction": "colsample", "colsample_bytree": "colsample",
            "bagging_fraction": "subsample", "subsample": "subsample",
            "lambda_l1": "l1", "lambda_l2": "l2",
            "min_data_in_leaf": "min_data", "num_boost_round": "rounds",
            "early_stopping_rounds": "early_stop", "seed": "seed",
        }
        for cfg_key, arg_key in mapping.items():
            if cfg_key in cfg:
                setattr(args, arg_key, cfg[cfg_key])
        # bagging_freq
        if "bagging_freq" in cfg:
            args.bagging_freq = cfg["bagging_freq"]

    params = {
        "objective": "regression",
        "metric": "rmse",
        "boosting_type": "gbdt",
        "num_leaves": args.leaves,
        "learning_rate": args.lr,
        "feature_fraction": args.colsample,
        "lambda_l1": args.l1,
        "lambda_l2": args.l2,
        "min_data_in_leaf": args.min_data,
        "verbosity": -1,
        "seed": args.seed,
    }
    if args.depth > 0:
        params["max_depth"] = args.depth
    if args.subsample < 1.0:
        params["bagging_fraction"] = args.subsample
        params["bagging_freq"] = args.bagging_freq if args.bagging_freq > 0 else 1

    print(f"Params: num_leaves={args.leaves}  lr={args.lr}  "
          f"colsample={args.colsample}  subsample={args.subsample}  "
          f"l1={args.l1}  l2={args.l2}  depth={args.depth}", file=sys.stderr)
    return params


def get_symbols(con, data_dir, symbols_arg):
    if symbols_arg:
        return [s.strip() for s in symbols_arg.split(",") if s.strip()]
    sym_file = f"{data_dir}/symbols.parquet"
    try:
        rows = con.sql(f"SELECT name FROM read_parquet('{sym_file}')").fetchall()
        return [r[0] for r in rows]
    except Exception as e:
        print(f"Error reading symbols: {e}", file=sys.stderr)
        sys.exit(1)


def load_training_data(con, symbols, data_dir, from_date, to_date, target_days):
    all_dfs = []
    for sym in symbols:
        market = "US"
        try:
            mr = con.sql(
                f"SELECT market FROM read_parquet('{data_dir}/symbols.parquet') "
                f"WHERE name = '{sym}'"
            ).fetchone()
            if mr:
                market = mr[0]
        except Exception:
            pass

        hist_file = f"{data_dir}/{market}/historical/{sym}.parquet"
        ind_file = f"{data_dir}/{market}/indicators/{sym}.parquet"

        hist = con.sql(f"""
            SELECT timestamp::DATE AS date, close
            FROM read_parquet('{hist_file}')
            WHERE interval = '1d'
              AND timestamp >= '{from_date}'::DATE
              AND timestamp <= '{to_date}'::DATE
            ORDER BY timestamp
        """).df()
        if hist.empty:
            print(f"  [skip] No data for {sym}", file=sys.stderr)
            continue

        ind = con.sql(f"""
            SELECT timestamp::DATE AS date, indicator_name, value
            FROM read_parquet('{ind_file}')
            WHERE interval = '1d'
              AND timestamp >= '{from_date}'::DATE
              AND timestamp <= '{to_date}'::DATE
        """).df()
        if ind.empty:
            print(f"  [skip] No indicators for {sym}", file=sys.stderr)
            continue

        pivoted = ind.pivot_table(
            index="date", columns="indicator_name", values="value", aggfunc="first",
        )
        pivoted.columns = pivoted.columns.tolist()

        merged = hist.merge(pivoted, on="date", how="inner")
        if merged.empty:
            continue

        close_col = merged["close"]
        fwd = close_col.shift(-target_days)
        merged["target"] = (fwd - close_col) / close_col
        merged["symbol"] = sym
        all_dfs.append(merged)

    if not all_dfs:
        print("No data loaded!", file=sys.stderr)
        sys.exit(1)

    result = pd.concat(all_dfs, ignore_index=True)
    return result.sort_values("date").reset_index(drop=True)


def main():
    args = parse_args()
    params = load_hp(args)
    con = duckdb.connect(":memory:")
    symbols = get_symbols(con, args.data_dir, args.symbols)
    print(f"Symbols ({len(symbols)}): {', '.join(symbols)}", file=sys.stderr)
    print(f"Range: {args.from_date} to {args.to_date}", file=sys.stderr)

    df = load_training_data(con, symbols, args.data_dir,
                            args.from_date, args.to_date, args.target)
    print(f"Rows: {len(df)}, Cols: {len(df.columns)}", file=sys.stderr)

    feature_cols = [c for c in df.columns
                    if c not in ("date", "symbol", "close", "target")]
    y = df["target"].astype(float)
    X = df[feature_cols].astype(float)
    mask = y.notna()
    X, y = X[mask], y[mask]
    dates = df.loc[mask, "date"]

    # Determine train/test date boundaries
    if args.train_from or args.train_to or args.test_from or args.test_to:
        train_from = args.train_from or args.from_date
        train_to = args.train_to or args.test_from or args.from_date
        test_from = args.test_from or train_to
        test_to = args.test_to or args.to_date
        train_mask = (dates >= train_from) & (dates <= train_to)
        test_mask = (dates >= test_from) & (dates <= test_to)
        print(f"Train: --train-from {train_from} --train-to {train_to}", file=sys.stderr)
        print(f"Test:  --test-from {test_from} --test-to {test_to}", file=sys.stderr)
    else:
        # Default: 80/20 temporal split of unique dates
        unique_dates = sorted(dates.unique())
        cutoff = unique_dates[int(len(unique_dates) * 0.8)]
        train_mask = dates <= cutoff
        test_mask = dates > cutoff
        print(f"Train: dates <= {cutoff}  (80/20 split)", file=sys.stderr)
        print(f"Test:  dates >  {cutoff}", file=sys.stderr)

    X_train, X_test = X[train_mask], X[test_mask]
    y_train, y_test = y[train_mask], y[test_mask]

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
        params, train_data,
        valid_sets=[test_data],
        num_boost_round=args.rounds,
        callbacks=[lgb.early_stopping(args.early_stop), lgb.log_evaluation(50)],
    )
    model.save_model(args.model)
    print(f"Saved: {args.model}", file=sys.stderr)


if __name__ == "__main__":
    main()
