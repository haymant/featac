#!/usr/bin/env python3
"""Display feature importance and tree rules from a trained LightGBM model.

Usage:
  python3 scripts/show_importance.py featac_model.txt
  python3 scripts/show_importance.py featac_model.txt --dump > trees.json
"""
import json
import sys
import pandas as pd
import lightgbm as lgb

MODEL_FILE = sys.argv[1] if len(sys.argv) > 1 else "featac_model.txt"
DUMP_MODE = "--dump" in sys.argv

model = lgb.Booster(model_file=MODEL_FILE)

if DUMP_MODE:
    # Full JSON dump: feature map + all trees
    feature_names = model.feature_name()
    feature_map = {i: name for i, name in enumerate(feature_names)}
    raw = model.dump_model()
    output = {
        "feature_map": feature_map,
        "num_trees": len(raw["tree_info"]),
        "trees": raw["tree_info"],
    }
    json.dump(output, sys.stdout, indent=2)
    print()
    sys.exit(0)

# Gain-based importance (most used splits)
importance = pd.DataFrame({
    "feature": model.feature_name(),
    "gain": model.feature_importance(importance_type="gain"),
    "split": model.feature_importance(importance_type="split"),
}).sort_values("gain", ascending=False)

print("=== Top 20 Features by Gain ===\n")
print(importance.head(20).to_string(index=False))
print()

# Top-level split thresholds
df_trees = model.trees_to_dataframe()
roots = df_trees[df_trees["node_depth"] == 1]
print("=== Root Splits (first decisions) ===\n")
if not roots.empty:
    print(roots[["tree_index", "split_feature", "split_gain", "threshold"]].head(10).to_string(index=False))
else:
    print("(no root splits found)")
print()

# First tree structure
trees = model.dump_model()["tree_info"]
print(f"=== First tree structure ({len(trees)} total trees) ===\n")
print(trees[0]["tree_structure"])
