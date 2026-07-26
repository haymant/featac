#pragma once

#include "backtest/types.hpp"
#include "backtest/portfolio.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace featac {

// ---------------------------------------------------------------------------
// Performance — calculates all performance metrics from a Portfolio and
// benchmark NAV series.
// ---------------------------------------------------------------------------
class Performance {
public:
    Performance() = default;

    /// Compute all metrics from the portfolio and benchmark data.
    PerformanceSummary compute(const Portfolio& portfolio) const;

    /// Format summary as a markdown table.
    std::string to_table(const PerformanceSummary& ps,
                         const std::string& benchmark_name) const;

    /// Format summary as JSON.
    std::string to_json(const PerformanceSummary& ps,
                        const std::string& benchmark_name) const;
};

} // namespace featac
