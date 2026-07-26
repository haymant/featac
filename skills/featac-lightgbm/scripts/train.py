#!/usr/bin/env python3
"""Train a LightGBM model directly from DuckDB Parquet cache.

Usage:
  python3 scripts/train.py --model model.txt \\
    --from 2020-01-01 --to 2024-12-31 \\
    --symbols AAPL,MSFT --data-dir .data

If --symbols is omitted, uses all symbols from the symbols registry.
"""
import argparse
import sys

import duckdb
import lightgbm as lgb
import pandas as pd


def parse_args():
    p = argparse.ArgumentParser()
    p.add_argument("--model", required=True, help="Output model path")
    p.add_argument("--from", dest="from_date", required=True)
    p.add_argument("--to", dest="to_date", required=True)
    p.add_argument("--symbols", help="Comma-separated symbols (default: all)")
    p.add_argument("--data-dir", default=".data", help="FEATAC_DATA_DIR")
    p.add_argument("--target", type=int, default=1, help="Forward-return days (default: 1)")
    return p.parse_args()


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

    unique_dates = sorted(dates.unique())
    cutoff = unique_dates[int(len(unique_dates) * 0.8)]
    train_mask = dates <= cutoff

    X_train, X_test = X[train_mask], X[~train_mask]
    y_train, y_test = y[train_mask], y[~train_mask]

    print(f"Train: {len(X_train)} (dates <= {cutoff})", file=sys.stderr)
    print(f"Test:  {len(X_test)} (dates >  {cutoff})", file=sys.stderr)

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
        num_boost_round=500,
        callbacks=[lgb.early_stopping(50), lgb.log_evaluation(50)],
    )
    model.save_model(args.model)
    print(f"Saved: {args.model}", file=sys.stderr)


if __name__ == "__main__":
    main()
