#pragma once

#include "backtest/types.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace featac {

// ---------------------------------------------------------------------------
// ModelPredictor — loads a LightGBM .txt model and runs batch predictions
// via a Python subprocess (backtest_predict.py).
// ---------------------------------------------------------------------------
class ModelPredictor {
public:
    /// Load model metadata (feature names) from a .txt model file.
    /// The file is parsed to extract feature_name lines.
    bool load(const std::string& model_path);

    /// Batch predict all feature rows.
    /// Input: CSV with columns date,symbol,feat1,feat2,...
    /// Output: path to predictions CSV (date,symbol,predicted_return).
    /// Returns the predictions as a map: date → {symbol → predicted_return}.
    std::unordered_map<std::string,
        std::unordered_map<std::string, double>>
    predict(const std::string& features_csv_path,
            const std::string& output_csv_path);

    /// Convenience: write a feature CSV then predict.
    std::unordered_map<std::string,
        std::unordered_map<std::string, double>>
    predict_from_data(const std::vector<std::string>& dates,
                      const std::vector<std::string>& symbols,
                      const std::vector<std::string>& feature_names,
                      const std::vector<std::vector<std::vector<double>>>& feature_matrix,
                      const std::string& output_dir);

    const std::vector<std::string>& feature_names() const { return feature_names_; }
    bool loaded() const { return loaded_; }

private:
    bool loaded_ = false;
    std::string model_path_;
    std::vector<std::string> feature_names_;
    std::string predict_script_path_;
};

} // namespace featac
