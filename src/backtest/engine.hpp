#pragma once

#include "backtest/types.hpp"
#include "backtest/portfolio.hpp"
#include "backtest/predictor.hpp"
#include "backtest/strategy.hpp"
#include "backtest/performance.hpp"
#include "cache/duckdb_manager.hpp"
#include "service/indicator_service.hpp"

#include <memory>
#include <string>
#include <vector>

namespace featac {

// ---------------------------------------------------------------------------
// BacktestEngine — orchestrates the entire backtest run.
// ---------------------------------------------------------------------------
class BacktestEngine {
public:
    BacktestEngine(std::shared_ptr<DuckDBManager> cache,
                   std::shared_ptr<IndicatorService> service);

    /// Run a backtest with the given config.
    /// Returns 0 on success, 1 on error.
    int run(const BacktestConfig& config);

private:
    /// Load OHLCV + indicators from cache, aligned by date.
    AlignedFeatures load_aligned_features(const BacktestConfig& config);

    /// Fetch benchmark OHLCV data and return a NAV series normalized to starting cash.
    std::vector<double> load_benchmark(const BacktestConfig& config);

    /// Write CSV output files (trades, nav, signals).
    void write_csv_output(const std::string& dir,
                          const Portfolio& portfolio,
                          const PerformanceSummary& ps,
                          const std::vector<SignalRecord>& signal_log);

    std::shared_ptr<DuckDBManager> cache_;
    std::shared_ptr<IndicatorService> service_;
};

} // namespace featac
