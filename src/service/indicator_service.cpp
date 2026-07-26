#include "service/indicator_service.hpp"

#include "util/logging.hpp"

#include <chrono>
#include <stdexcept>

namespace featac {

IndicatorService::IndicatorService() : cache_(std::make_shared<DuckDBManager>()) {}

std::vector<OHLCVBar> IndicatorService::ensure_history(
    const std::string& symbol, const std::string& interval,
    const std::string& from, const std::string& to,
    const std::string& source) {
    if (cache_->has_historical_data(symbol, interval, from, to)) {
        LOG_DEBUG("Cache hit for history: " + symbol);
        return cache_->get_historical_data(symbol, interval, from, to);
    }

    LOG_INFO("Cache miss for history: " + symbol);

    std::vector<OHLCVBar> bars;
    if (source == "alpaca") {
        bars = alpaca_.fetch(symbol, interval, from, to);
    } else {
        bars = yahoo_.fetch(symbol, interval, from, to);
    }

    if (bars.empty()) {
        throw std::runtime_error("No data returned for symbol: " + symbol
                                 + " (source=" + source + ")");
    }
    cache_->store_historical_data(symbol, interval, bars);
    cache_->mark_history_cached(symbol, interval, from, to);
    return bars;
}

void IndicatorService::ensure_indicators(
    const std::string& symbol, const std::string& interval,
    const std::string& from, const std::string& to,
    const std::vector<OHLCVBar>& bars,
    const std::vector<IndicatorSpec>& specs) {
    std::vector<IndicatorSpec> to_compute;
    for (const auto& spec : specs) {
        if (!cache_->has_indicator(symbol, interval, from, to, spec)) {
            to_compute.push_back(spec);
        }
    }
    if (to_compute.empty()) {
        LOG_DEBUG("Cache hit for indicators: " + symbol);
        return;
    }

    LOG_INFO("Computing " + std::to_string(to_compute.size()) + " indicators for: " + symbol);
    const auto t0 = std::chrono::steady_clock::now();
    const auto merged = IndicatorCalculator::compute_all(bars, to_compute);
    const auto talib_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    const auto t1 = std::chrono::steady_clock::now();
    cache_->store_all_indicators(symbol, interval, to_compute, merged);
    for (const auto& spec : to_compute) {
        cache_->mark_indicator_cached(symbol, interval, spec, from, to);
    }
    const auto insert_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t1).count();
    LOG_INFO("Computed " + std::to_string(to_compute.size()) + " indicators for "
             + symbol + " (ta-lib: " + std::to_string(talib_ms)
             + "ms, insert: " + std::to_string(insert_ms) + "ms)");
}

std::vector<SymbolResponse> IndicatorService::get_indicators(
    const std::vector<std::string>& symbols,
    const std::string& from,
    const std::string& to,
    const std::string& interval,
    const std::vector<std::string>& indicator_names,
    const std::string& source) {
    const auto specs = parse_indicator_list(indicator_names);
    std::vector<SymbolResponse> responses;

    for (const auto& symbol : symbols) {
        SymbolResponse resp;
        resp.symbol = symbol;
        resp.interval = interval;
        resp.from = from;
        resp.to = to;

        const auto bars = ensure_history(symbol, interval, from, to, source);
        ensure_indicators(symbol, interval, from, to, bars, specs);
        resp.data = cache_->get_indicators_with_ohlcv(symbol, interval, from, to, specs);
        responses.push_back(std::move(resp));
    }
    return responses;
}

std::vector<SymbolResponse> IndicatorService::get_history(
    const std::vector<std::string>& symbols,
    const std::string& from,
    const std::string& to,
    const std::string& interval,
    const std::string& source) {
    std::vector<SymbolResponse> responses;

    for (const auto& symbol : symbols) {
        SymbolResponse resp;
        resp.symbol = symbol;
        resp.interval = interval;
        resp.from = from;
        resp.to = to;

        const auto bars = ensure_history(symbol, interval, from, to, source);
        for (const auto& bar : bars) {
            IndicatorRow row;
            row.date = bar.date;
            row.timestamp = bar.timestamp;
            row.values["open"] = bar.open;
            row.values["high"] = bar.high;
            row.values["low"] = bar.low;
            row.values["close"] = bar.close;
            row.values["volume"] = static_cast<double>(bar.volume);
            row.values["adjusted_close"] = bar.adjusted_close;
            resp.data.push_back(std::move(row));
        }
        responses.push_back(std::move(resp));
    }
    return responses;
}

}  // namespace featac
