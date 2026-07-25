#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace featac {

struct OHLCVBar {
    std::string date;  // YYYY-MM-DD or ISO timestamp
    int64_t timestamp = 0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    int64_t volume = 0;
    double adjusted_close = 0.0;
};

struct IndicatorSpec {
    std::string name;       // e.g. SMA20, RSI14
    std::string type;       // SMA, EMA, RSI, MACD, BOLLINGER, ATR
    int period = 0;
    int period2 = 0;        // MACD slow / Bollinger unused
    int signal = 0;         // MACD signal period
    double stddev = 2.0;    // Bollinger bands
    std::string params_key; // cache key fragment
};

struct IndicatorRow {
    std::string date;
    int64_t timestamp = 0;
    std::map<std::string, double> values;
};

struct SymbolResponse {
    std::string symbol;
    std::string interval;
    std::string from;
    std::string to;
    std::vector<IndicatorRow> data;
};

struct ServiceConfig {
    int port = 8080;
    std::string host = "0.0.0.0";
    std::vector<std::string> default_indicators = {
        "SMA20", "EMA50", "RSI14", "MACD", "BOLLINGER20", "ATR14"
    };
    std::string log_level = "info";
};

struct IndicatorMeta {
    std::string name;
    std::string category;
    std::string description;
};

std::vector<IndicatorSpec> parse_indicator_list(const std::vector<std::string>& names);
std::vector<std::string> split_csv(const std::string& value);

/// Infer market from a Yahoo Finance symbol suffix.
///   "0700.HK" → "HK", "600519.SS" → "CN", "9988.T" → "JP"
///   No suffix → "US"
std::string detect_market(const std::string& symbol);

/// Generate the full indicator list: for each numbered type, three typical
/// period variants; for each named type, one entry.  Used when the user
/// omits --indicators.
std::vector<std::string> default_all_indicators();

/// Return metadata (name, category, description) for all supported indicators.
const std::vector<IndicatorMeta>& get_indicator_metadata();

}  // namespace featac
