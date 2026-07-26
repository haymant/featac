#include "backtest/predictor.hpp"

#include "util/logging.hpp"

#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <regex>
#include <sstream>
#include <unordered_set>

namespace featac {

static std::string find_script() {
    // Look relative to CWD: skills/featac-backtesting/scripts/backtest_predict.py
    const std::string candidates[] = {
        "skills/featac-backtesting/scripts/backtest_predict.py",
        "../skills/featac-backtesting/scripts/backtest_predict.py",
    };
    for (const auto& p : candidates) {
        std::ifstream f(p);
        if (f.good()) return p;
    }
    return "skills/featac-backtesting/scripts/backtest_predict.py";
}

bool ModelPredictor::load(const std::string& model_path) {
    model_path_ = model_path;
    predict_script_path_ = find_script();

    std::ifstream f(model_path);
    if (!f.is_open()) {
        LOG_ERROR("Cannot open model file: " + model_path);
        return false;
    }

    std::string line;
    std::regex feat_re(R"(feature_name\[(\d+)\]:\s*(.*))");
    std::regex feat_names_re(R"(^feature_names=(.*)$)");
    while (std::getline(f, line)) {
        std::smatch m;
        if (std::regex_match(line, m, feat_re)) {
            feature_names_.push_back(m[2].str());
        } else if (std::regex_match(line, m, feat_names_re)) {
            // feature_names=name1 name2 name3 ... (space-separated)
            std::string names = m[1].str();
            std::stringstream ss(names);
            std::string name;
            while (ss >> name) {
                feature_names_.push_back(name);
            }
        }
    }

    if (feature_names_.empty()) {
        LOG_ERROR("No features found in model file: " + model_path);
        return false;
    }

    loaded_ = true;
    LOG_INFO("Loaded model: " + model_path
             + " (" + std::to_string(feature_names_.size()) + " features)");
    return true;
}

std::unordered_map<std::string, std::unordered_map<std::string, double>>
ModelPredictor::predict(const std::string& features_csv_path,
                        const std::string& output_csv_path) {
    std::unordered_map<std::string, std::unordered_map<std::string, double>> result;

    if (!loaded_) {
        LOG_ERROR("Model not loaded");
        return result;
    }

    // Build command — try venv Python first, fall back to system python3
    std::string python = ".venv/bin/python";
    { std::ifstream f(python); if (!f.good()) python = "python3"; }
    std::string cmd = python + " " + predict_script_path_ + " "
                      + model_path_ + " "
                      + features_csv_path + " "
                      + output_csv_path + " 2>/dev/null";

    LOG_DEBUG("Running: " + cmd);
    int rc = std::system(cmd.c_str());
    if (rc != 0) {
        LOG_ERROR("Prediction script failed (exit=" + std::to_string(rc) + ")");
        return result;
    }

    // Read predictions CSV
    std::ifstream in(output_csv_path);
    if (!in.is_open()) {
        LOG_ERROR("Cannot read predictions: " + output_csv_path);
        return result;
    }

    std::string header_line;
    std::getline(in, header_line); // skip header

    std::string row_line;
    while (std::getline(in, row_line)) {
        if (row_line.empty()) continue;
        std::stringstream ss(row_line);
        std::string date, symbol, pred_str;
        std::getline(ss, date, ',');
        std::getline(ss, symbol, ',');
        std::getline(ss, pred_str, ',');
        if (date.empty() || symbol.empty()) continue;
        double pred = 0.0;
        try { pred = std::stod(pred_str); } catch (...) {}
        result[date][symbol] = pred;
    }

    LOG_INFO("Read " + std::to_string(result.size()) + " prediction dates");
    return result;
}

std::unordered_map<std::string, std::unordered_map<std::string, double>>
ModelPredictor::predict_from_data(
    const std::vector<std::string>& dates,
    const std::vector<std::string>& symbols,
    const std::vector<std::string>& feature_names,
    const std::vector<std::vector<std::vector<double>>>& feature_matrix,
    const std::string& output_dir)
{
    // Write features CSV
    std::string feat_csv = output_dir + "/_features.csv";
    std::ofstream out(feat_csv);
    if (!out.is_open()) {
        LOG_ERROR("Cannot write features CSV: " + feat_csv);
        return {};
    }

    // Header
    out << "date,symbol";
    for (const auto& fn : feature_names) out << "," << fn;
    out << "\n";

    // Rows: for each date, for each symbol
    for (size_t d = 0; d < dates.size(); ++d) {
        for (size_t s = 0; s < symbols.size(); ++s) {
            out << dates[d] << "," << symbols[s];
            const auto& feats = feature_matrix[s][d];
            for (double v : feats) {
                out << "," << std::fixed << std::setprecision(8) << v;
            }
            out << "\n";
        }
    }
    out.close();
    LOG_INFO("Wrote " + std::to_string(dates.size() * symbols.size())
             + " feature rows -> " + feat_csv);

    std::string pred_csv = output_dir + "/_predictions.csv";
    return predict(feat_csv, pred_csv);
}

} // namespace featac
