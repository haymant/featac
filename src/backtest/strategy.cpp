#include "backtest/strategy.hpp"

#include <algorithm>
#include <unordered_set>

namespace featac {

TopKStrategy::TopKStrategy(int topk)
    : topk_(topk)
{
}

std::vector<Signal> TopKStrategy::generate_signals(
    const std::unordered_map<std::string, double>& predictions,
    const std::unordered_map<std::string, Position>& current_positions) const
{
    std::vector<Signal> signals;

    if (predictions.empty()) {
        // No predictions today — sell everything
        for (const auto& [sym, pos] : current_positions) {
            if (pos.shares > 0) {
                signals.push_back({Signal::SELL, sym, pos.shares, 0.0});
            }
        }
        return signals;
    }

    // Filter to only symbols with POSITIVE predicted returns.
    // A model that predicts negative returns should not generate long signals.
    std::vector<std::pair<std::string, double>> positive;
    for (const auto& [sym, pred] : predictions) {
        if (pred > 0.0) positive.emplace_back(sym, pred);
    }

    // Sort positive symbols by predicted_return descending
    std::sort(positive.begin(), positive.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });

    // Top K positive symbols → BUY
    std::unordered_set<std::string> top_set;
    for (int i = 0; i < topk_ && i < static_cast<int>(positive.size()); ++i) {
        top_set.insert(positive[i].first);
        signals.push_back({Signal::BUY, positive[i].first, 0, 0.0});
    }

    // Symbols we currently hold but are NOT in top K (or predictions went
    // negative) → SELL (free up cash and stop losses)
    for (const auto& [sym, pos] : current_positions) {
        if (pos.shares > 0 && top_set.find(sym) == top_set.end()) {
            signals.push_back({Signal::SELL, sym, pos.shares, 0.0});
        }
    }

    return signals;
}

} // namespace featac
