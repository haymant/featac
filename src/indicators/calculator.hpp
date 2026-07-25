#pragma once

#include "models/types.hpp"

#include <vector>

namespace featac {

/**
 * Standard TA technical indicator engine.
 *
 * Implements standard TA formulas for SMA, EMA, RSI, MACD,
 * Bollinger Bands, and ATR.
 */
class IndicatorCalculator {
public:
    static std::vector<IndicatorRow> compute(const std::vector<OHLCVBar>& bars,
                                             const IndicatorSpec& spec);
    static std::vector<IndicatorRow> compute_all(
        const std::vector<OHLCVBar>& bars,
        const std::vector<IndicatorSpec>& specs);
};

}  // namespace featac
