#pragma once

#include "backtest/types.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace featac {

// ---------------------------------------------------------------------------
// Portfolio — tracks cash, positions, trades, and daily NAV.
// Inspired by hikyuu's TradeManager but simplified for multi-symbol
// equal-weight top-K strategies.
// ---------------------------------------------------------------------------
class Portfolio {
public:
    explicit Portfolio(double init_cash);

    /// Execute a set of signals for the given date.
    /// Uses equal-weight position sizing: cash / number_of_signals per position.
    void execute(const std::vector<Signal>& signals,
                 const std::unordered_map<std::string, double>& prices,
                 double commission_pct,
                 double slippage_pct);

    /// Mark-to-market all positions at end-of-day.
    void mark_to_market(const std::unordered_map<std::string, double>& prices,
                        const std::string& date,
                        double benchmark_nav);

    // Accessors
    double cash() const { return cash_; }
    double market_value() const { return market_value_; }
    double nav() const { return cash_ + market_value_; }
    double total_return_pct() const;
    double init_cash() const { return init_cash_; }

    const std::vector<TradeRecord>& trades() const { return trades_; }
    const std::vector<DailyNav>& daily_navs() const { return daily_navs_; }
    const std::unordered_map<std::string, Position>& positions() const { return positions_; }

    void clear();

private:
    double init_cash_;
    double cash_ = 0.0;
    double market_value_ = 0.0;
    double prev_nav_ = 0.0;

    std::unordered_map<std::string, Position> positions_;
    std::vector<TradeRecord> trades_;
    std::vector<DailyNav> daily_navs_;
};

} // namespace featac
