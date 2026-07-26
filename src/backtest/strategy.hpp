#pragma once

#include "backtest/types.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace featac {

// ---------------------------------------------------------------------------
// TopKStrategy — generates BUY/SELL signals by ranking symbols by their
// predicted next-day return and holding the top K.
// ---------------------------------------------------------------------------
class TopKStrategy {
public:
    explicit TopKStrategy(int topk);

    /// Generate signals for one bar day.
    /// predictions: {symbol → predicted_return}
    /// current_positions: {symbol → Position} — currently held positions
    std::vector<Signal> generate_signals(
        const std::unordered_map<std::string, double>& predictions,
        const std::unordered_map<std::string, Position>& current_positions) const;

    int topk() const { return topk_; }
    void set_topk(int k) { topk_ = k; }

private:
    int topk_;
};

} // namespace featac
